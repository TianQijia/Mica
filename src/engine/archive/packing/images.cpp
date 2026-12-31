// Select and verify image records, including cross-image candidates.
#include "writer.hpp"
#include "../container/progress.hpp"
#include "../formats/jpeg_exact.hpp"
#include "../layers/layers.hpp"
#include "../../common/codec_progress.hpp"
#include "../../gpu/common/gpu.hpp"
#include "../../image/services/choice.hpp"
#include "../../image/services/pixel_codec.hpp"
#include <zstd.h>
#include <algorithm>
#include <cstdlib>
#include <limits>
#include <utility>

namespace shp {
bool Options::canTrain(u32 w,u32 h)const{
    return gpu&&u64(w)*h>=65536&&*gpuDevice();
}

unsigned Writer::balancedKey(const Picture& p,uint8_t family,bool train){
    const u64 area=u64(p.w)*p.h;
    return family*8+4*train+(area>=65536)+(area>=1000000)+(area>=6000000);
}

PixelMode Writer::balanced(const Picture& p,const Entry& e,uint8_t family){
    const bool train=opt.canTrain(p.w,p.h);
    const unsigned key=balancedKey(p,family,train);
    {
        std::lock_guard<std::mutex> lock(winnerGate);
        auto known=winners.find(key);
        if(known!=winners.end())return known->second;
    }
    const shchoice::Sample sample(p.w,p.h,p.rgb.data());
    Picture patch{sample.w,sample.h,Bytes(sample.data,sample.data+3*size_t(sample.w)*sample.h)};
    // Time a complete, verified round trip on this device. SPD1 is the
    // first trial and wins exact ties. Storage cost is checked separately.
    PixelMode winner=shmode::Speed;
    auto fastest=Clock::duration::max();
    unsigned step=0;
    for(auto mode:shmode::balanced){
        if(shmode::get(mode).gpu()&&!train)continue;
        const string stage=string("抽样 ")+shpixel::codecs[mode].magic;
        progress.step(rows.size(),e.name,stage.c_str(),(e.type==Extended?.68:.72)+.001*++step,true);
        const auto start=Clock::now();
        auto candidate=encode(patch,mode);
        Picture check;
        if(candidate.empty()||!readImage(candidate,check))continue;
        const auto elapsed=Clock::now()-start;
        if(check.rgb==patch.rgb&&elapsed<fastest){fastest=elapsed;winner=mode;}
    }
    {
        std::lock_guard<std::mutex> lock(winnerGate);
        winners.emplace(key,winner);
    }
    return winner;
}

Bytes Writer::trial(const Picture& p,PixelMode mode,const Entry& e,unsigned index,unsigned count){
    const double start=e.type==Extended?.69:.73;
    const double span=(e.type==Extended?.08:.17)/count;
    string label=mode==shmode::Dual?"双路选优":shpixel::codecs[mode].magic;
    if(mode>=shmode::Jxl1&&mode<=shmode::Jxl7)label+=" e"+std::to_string(shpixel::preset(mode));
    if(mode>=shmode::Quick&&mode<=shmode::Light)label=shmode::get(mode).label;
    if(count>1)label+=" · 第"+std::to_string(index+1)+"档";
    const string stage="试压 "+label;
    progress.step(rows.size(),e.name,stage.c_str(),start+span*index,true);
    CodecProgress hook([&](const char*,double f){
        const auto detail=stage+" · "+std::to_string(int(f*100))+"%";
        progress.step(rows.size(),e.name,detail.c_str(),start+span*(index+.60*f));
    });
    auto result=encode(p,mode);
    if(result.empty())return {};
    if(shmode::get(mode).trained()){
        auto metric=mode==shmode::Mgd?mgd_metric:mode==shmode::Vivid?viv_metric:hue_metric;
        if(metric(1)>0){gpuFits++;gpuTime+=metric(0);}
    }
    const string verify="复核 "+label;
    progress.step(rows.size(),e.name,verify.c_str(),start+span*(index+.65),true);
    CodecProgress check([&](const char*,double f){
        const auto detail=verify+" · "+std::to_string(int(f*100))+"%";
        progress.step(rows.size(),e.name,detail.c_str(),start+span*(index+.65+.34*f));
    });
    Picture decoded;
    require(readImage(result,decoded)&&decoded.rgb==p.rgb,"SHC 像素回读失败");
    return result;
}

Bytes Writer::chooseShc(const Picture& p,const Entry& e,uint8_t family){
    if(opt.codec!=shmode::Auto)return trial(p,opt.codec,e);
    const bool train=opt.canTrain(p.w,p.h);
    auto first=opt.maximum?shmode::Dual:opt.forceShc?(train?shmode::Mgd:shmode::Fusion):balanced(p,e,family);
    constexpr PixelMode candidates[]={shmode::Speed,shmode::Turbo,shmode::Mgd,shmode::Hue,
        shmode::Vivid,shmode::Jxl3,shmode::Jxl1,shmode::Webp,shmode::Jxl7,shmode::Quick};
    const unsigned count=opt.maximum?1+std::size(candidates)-(train?0:3):(first==shmode::Fusion?1:2);
    auto shc=trial(p,first,e,0,count);
    if(opt.maximum){
        unsigned index=0;
        for(auto alt:candidates){
            if(!canTry())break;
            if(shmode::get(alt).gpu()&&!train)continue;
            ++index;
            auto other=extra([&]{return trial(p,alt,e,index,count);});
            if(!other.empty()&&(shc.empty()||other.size()<shc.size()))shc.swap(other);
        }
    }else if(first!=shmode::Fusion&&(shc.empty()||shc.size()>=e.size)){
        auto cpu=trial(p,shmode::Fusion,e,1,count);
        if(!cpu.empty()&&(shc.empty()||cpu.size()<shc.size()))shc.swap(cpu);
    }
    return shc;
}

void Writer::fitCaches(u64 work,u64 budget){
    // A reader has to hold the parents while decoding the current
    // canvas. Do not write dependencies it cannot restore at this budget.
    const u64 room=budget>work?budget-work:0;
    while(!jpegCache.empty()&&jpegBytes+cache.used>room){
        jpegBytes-=jpegCache.front().file.size();jpegCache.pop_front();
    }
    cache.trim(std::min<u64>(cacheCap,room-jpegBytes));
}

bool Writer::jpegGrid(Entry& e,Loaded& a){
    if(!opt.layers||a.panels.size()!=9||jpegCache.empty())return false;
    vector<const Bytes*> refs;
    vector<Tile> mapping;
    size_t total=0;
    for(u32 i=0;i<9;++i){
        const JpegParent* best=nullptr;
        unsigned distance=0xffffffffu;
        auto& t=a.panels[i];
        for(auto &item:jpegCache){
            const auto& parent=rows.at(item.id);
            if(parent.w*3!=a.w||parent.h*3!=a.h)continue;
            unsigned sum=0;
            for(size_t k=0;k<t.size();k++)sum+=std::abs(int(t[k])-int(item.pixels[k]));
            if(sum<distance){best=&item;distance=sum;}
        }
        if(!best||distance>t.size()*8)return false;
        total+=best->file.size();if(total>192*MiB)return false;
        refs.push_back(&best->file);
        mapping.push_back({best->id,0,0,(i%3)*(a.w/3),(i/3)*(a.h/3),a.w/3,a.h/3});
    }
    progress.step(rows.size(),e.name,"复核 JPEG 九宫格",.74);
    Bytes recipe;
    if(!jpegGridRecipe(a.file,refs,recipe)||recipe.size()+36>=a.packedJpeg.size()+24)return false;
    e.type=JpegGrid;e.layers=std::move(mapping);e.depth=1;selectPayload(e,recipe,false,a.file,a.hasOrdinary?&a.ordinary:nullptr);
    return true;
}

Bytes Writer::extendedFrame(Loaded& a,const Entry& e,Bytes stream,size_t id){
    auto data=shcFrame("IMG1",e.w,e.h,a.file);
    framePart(data,stream,imageCap);
    Bytes().swap(stream);
    Bytes alpha=a.alpha.empty()?Bytes{}:compressBlock(a.alpha,6);
    framePart(data,alpha,alphaCap);
    if(!alpha.empty())append(a.p->rgb,a.alpha);
    Bytes().swap(alpha);Bytes().swap(a.alpha);
    put(data,crc(a.p->rgb.data(),a.p->rgb.size()));
    progress.step(id,e.name,"保存格式修正数据",.78);
    std::unique_ptr<ZSTD_CCtx,decltype(&ZSTD_freeCCtx)> ctx(ZSTD_createCCtx(),ZSTD_freeCCtx);
    require(bool(ctx),"无法创建编码缓冲区");
    Bytes residual(ZSTD_compressBound(e.size));
    size_t bytes=ZSTD_compress_usingDict(ctx.get(),residual.data(),residual.size(),a.file.data(),
                             e.size,a.p->rgb.data(),a.p->rgb.size(),5);
    require(!ZSTD_isError(bytes),"图片修正数据编码失败");
    ctx.reset();
    residual.resize(bytes);append(data,residual);sealFrame(data,a.file);
    Bytes().swap(residual);a.p.reset();
    progress.step(id,e.name,"校验原始图片",.9,true);
    {
        CodecProgress verify([&](const char* stage,double f){
            const auto detail=string("校验原始图片 · ")+stage+" · "+std::to_string(int(100*f))+"%";
            progress.step(id,e.name,detail.c_str(),.9+.08*f);
        });
        require(readExtended(data,e)==a.file,"原图回读不一致");
    }
    return data;
}

void Writer::picture(Entry& e,Loaded& a,u64 pending){
    e.hash=a.hasFileHash?a.fileHash:sha(a.file);
    auto* prepared=a.hasOrdinary?&a.ordinary:nullptr;
    if(duplicate(e))return;
    if(a.independentPrepared){
        // The worker already produced and verified the complete frame,
        // including an IMG1 original-byte repair stream when applicable.
        // Only deterministic accounting and writes remain on the owner.
        if(a.preencoded.empty()){
            plainInstead(e,a.file,plan(a.file,true,true,prepared));return;
        }
        e.w=a.w;e.h=a.h;e.pixels=a.pixelHash;e.recipe=std::move(a.recipe);
        e.type=a.extended?Extended:rootKind(a.preencoded);
        require(e.type!=Plain);
        if(selectPayload(e,a.preencoded,false,a.file,prepared,&a.encodedParts)&&a.extended)++extended;
        return;
    }
    if(canTry()&&a.retain&&a.file.size()>=12&&!memcmp(a.file.data(),"RIFF",4)&&
       !memcmp(&a.file[8],"WEBP",4)){
        // Only maximum mode spends optional time replaying VP8L. The
        // main thread owns the budget. Workers never race to consume it.
        Input f;f.row=e;
        const auto start=Clock::now();
        const auto until=start+std::chrono::duration_cast<Clock::duration>(
            std::chrono::duration<double>(opt.seconds-spent));
        a=loadPic(f,rows.size(),false,std::move(a.file),until);
        spent+=std::chrono::duration<double>(Clock::now()-start).count();
    }
    // Include optimize and sources whose dimensions were unknown at scan.
    if(a.p||!a.packedJpeg.empty()){
        const u64 area=a.p?u64(a.p->w)*a.p->h:u64(a.w)*a.h;
        fitCaches(pending+shlimit::estimate(area,e.size),shlimit::budgetBytes());
    }
    if(!a.p){
        if(a.retain)++smallerPlain;
        if(!a.packedJpeg.empty()){
            e.type=Jpeg;e.w=a.w;e.h=a.h;
            if(jpegGrid(e,a))return;
            auto jpg=shcFrame("JPG1",e.w,e.h,a.file);
            append(jpg,a.packedJpeg);sealFrame(jpg,a.file);
            if(!selectPayload(e,jpg,false,a.file,prepared))return;
            if(opt.layers&&a.file.size()<=64*MiB){
                jpegBytes+=a.file.size();
                jpegCache.push_back({u32(rows.size()),a.thumbnail,std::move(a.file)});
                while(jpegBytes>64*MiB||jpegCache.size()>128){
                    jpegBytes-=jpegCache.front().file.size();jpegCache.pop_front();
                }
            }
        }else if(prepared){
            auto base=plan(a.file,true,true,prepared);commitPlan(e,a.file,base);
        }else payload(e,a.file,true);
        return;
    }
    const Picture& p=*a.p;
    require(validPixels(p.w,p.h)&&p.rgb.size()==u64(p.w)*p.h*3);
    progress.step(rows.size(),e.name,"查找跨图依赖",.63);
    e.pixels=sha(p.rgb);e.w=p.w;e.h=p.h;
    if(a.extended){
        e.type=Extended;
        progress.step(rows.size(),e.name,"编码 SHC 像素",.68);
        auto stream=a.encodingPrepared?std::move(a.preencoded):chooseShc(p,e);
        if(stream.empty()){
            plainInstead(e,a.file,plan(a.file,true,true,prepared));
            return;
        }
        auto data=extendedFrame(a,e,std::move(stream),rows.size());
        if(selectPayload(e,data,false,a.file,prepared))++extended;
        return;
    }
    e.recipe=std::move(a.recipe);
    const bool native=e.recipe.empty();
    // Candidate slots are compact. Only the final records use archive IDs.
    vector<const Picture*> refs;vector<u32> originals;
    // Oversized canvases get independent streams. This also avoids
    // reserving a second full canvas just to test a possible predictor.
    for(const auto& [id,im]:cache.images)if(p.rgb.size()<=cacheCap&&rows[id].depth<maxDepth){
        refs.push_back(im.get());originals.push_back(id);
    }
    Bytes delta;
    size_t best=std::numeric_limits<size_t>::max();
    auto consider=[&](Kind kind,Picture pred,vector<Tile> nodes){
        if(nodes.empty())return;
        auto& d=pred.rgb;require(d.size()==p.rgb.size());
        bool changed=false;
        const bool onGpu=opt.gpu&&d.size()>=256*1024&&gpuDelta(p.rgb,d,changed);
        if(onGpu)++gpuDiffs;
        else for(size_t i=0;i<d.size();i++){
            d[i]=uint8_t(p.rgb[i]-d[i]);changed|=d[i]!=0;
        }
        if(!changed)d.clear();
        size_t cost=nodes.size()*(kind==Tiles?28:20)+8;
        for(size_t i=0;i<d.size()&&cost<best;i+=blockCap){
            Bytes part(d.begin()+i,d.begin()+std::min(d.size(),i+blockCap));
            cost+=std::min(part.size(),compressBlock(part,opt.fast?1:6).size())+44;
        }
        if(cost>=best)return;
        u32 depth=0;
        for(auto &l:nodes){
            l.parent=originals.at(l.parent);depth=std::max(depth,rows[l.parent].depth+1);
        }
        e.type=kind;e.layers=std::move(nodes);e.depth=depth;best=cost;delta=std::move(d);
    };
    if(opt.layers&&!refs.empty()){
        auto layers=discover(p,refs);
        if(!layers.empty()){
            vector<Tile> parts;
            for(auto l:layers)parts.push_back({l.parent,0,0,l.x,l.y,l.w,l.h});
            consider(Layers,compose(p.w,p.h,layers,refs),std::move(parts));
        }
    }
    if(opt.dict&&!refs.empty()&&best>2048){
        auto tiles=lookup(p,refs);
        if(!tiles.empty()){
            u64 area=0;
            for(auto t:tiles)area+=u64(t.w)*t.h;
            if(area*8>=u64(p.w)*p.h){
                auto pred=mosaic(p.w,p.h,tiles,refs);
                consider(Tiles,std::move(pred),std::move(tiles));
            }
        }
    }
    Bytes shc;
    // Layer residuals of a few KiB already beat any plausible independent
    // coding of a large composite. Avoid re-encoding that entire frame.
    const bool compact=best<2048&&best+e.recipe.size()+128<a.file.size()/4;
    progress.step(rows.size(),e.name,"编码 SHC",.72);
    if(!native&&!compact){
        shc=a.encodingPrepared?std::move(a.preencoded):chooseShc(p,e,e.recipe[0]);
        if(shc.empty()){
            plainInstead(e,a.file,plan(a.file,true,true,prepared));
            return;
        }
    }
    progress.step(rows.size(),e.name,"校验重编码",.91);
    bool useLayer=compact||best<(native?a.file.size():shc.size());
    // A pre-existing SHC can be replaced by a recipe only if the exact SHC
    // bitstream is reproducible, not just the decoded pixels.
    if(native&&useLayer&&(std::memcmp(a.file.data(),"FUS1",4)||encode(p)!=a.file))useLayer=false;
    if(useLayer){
        Bytes().swap(shc);
        // Check only the chosen predictor, with its actual saved order.
        vector<const Picture*> parents;
        vector<Tile> local=e.layers;
        vector<Layer> resized;
        std::map<u32,u32> table;
        for(auto &l:local){
            auto [it,fresh]=table.emplace(l.parent,u32(parents.size()));
            if(fresh)parents.push_back(cache.images.at(l.parent).get());
            l.parent=it->second;
            if(e.type==Layers)resized.push_back({l.parent,l.x,l.y,l.w,l.h});
        }
        auto predicted=e.type==Tiles?mosaic(e.w,e.h,local,parents):compose(e.w,e.h,resized,parents);
        for(size_t k=0;k<delta.size();k++)predicted.rgb[k]+=delta[k];
        require(predicted.rgb==p.rgb,"跨图预测回读失败");
        if(!selectPayload(e,delta,true,a.file,prepared))return;
    }else{
        Bytes().swap(delta);
        const auto &src=native?a.file:shc;
        e.type=rootKind(src);require(e.type!=Plain);e.layers.clear();e.depth=0;
        if(!selectPayload(e,src,false,a.file,prepared))return;
    }
    // Independent archives cannot refer to another canvas. Holding
    // decoded images in a FIFO here only consumes memory/read-ahead slots.
    if(opt.layers||opt.dict)cache.keep(u32(rows.size()),a.p);
}
}
