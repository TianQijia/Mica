#include "reader.hpp"
#include "image_records.hpp"
#include "../formats/formats.hpp"
#include "../../image/input/convert.hpp"
#include "progress.hpp"
#include "work_queue.hpp"
#include "../formats/jpeg_exact.hpp"
#include "../layers/layers.hpp"
#include "../../common/codec_progress.hpp"
#include <algorithm>
#include <deque>
#include <future>
#include <set>
#include <utility>

namespace shp {
using shfile::Stage;

Archive::Archive(const fs::path &p):in(shfile::inputPath(p),std::ios::binary|std::ios::ate){
    auto n=in.tellg();require(n>=std::streamoff(8+footer),"归档过短或无法读取");
    packed=u64(n);
    in.seekg(0);auto header=readN(in,8);require(!memcmp(header.data(),magic,8),"非 SHPACK1 文件");
    in.seekg(n-std::streamoff(footer));
    auto f=readN(in,footer);Reader r{f};
    u64 packedSize=r.big(),indexSize=r.big();auto hash=r.digest();
    require(!memcmp(r.take(8),tail,8)&&packedSize<=indexCap&&indexSize<=indexCap&&packedSize<=packed-8-footer);
    auto offset=packed-footer-packedSize;
    in.seekg(offset);auto z=readN(in,packedSize);require(sha(z)==hash,"目录校验失败");
    auto b=inflateBlock(z,indexSize);parse(b,offset);
}

Bytes Archive::block(u32 id){
    const Block& b=blocks.at(id);
    Bytes raw;
    {
        std::lock_guard<std::mutex> lock(readGate);
        in.seekg(b.offset);raw=readN(in,b.packed);
    }
    require(sha(raw)==b.hash,"数据块校验失败");
    if(b.packed==b.size)return raw;
    return inflateBlock(raw,b.size);
}

Bytes Archive::payload(const Entry& e){
    // Only materialize a bounded image record. Ordinary files use
    // extract()'s streaming loop even when they exceed 32-bit size_t.
    u64 n=0;for(u32 id:e.ids)n+=blocks[id].size;
    Bytes r;
    require(n<=std::min<u64>(r.max_size(),shlimit::budgetBytes()),"图片数据超出可用内存预算");
    r.reserve(size_t(n));for(u32 id:e.ids)append(r,block(id));return r;
}

std::shared_ptr<Picture> Archive::reconstruct(const Entry& e,const Plan& plan){
    auto p=std::make_shared<Picture>();
    if(!e.composite()){
        auto bytes=payload(e);
        require(rootKind(bytes)==e.type&&readImage(bytes,*p,e.w,e.h),"SHC 数据损坏");
    }else{
        std::map<u32,u32> map;
        vector<const Picture*> refs;
        vector<Tile> parts=e.layers;
        vector<Layer> layers;
        for(auto& l:parts){
            auto [slot,added]=map.emplace(l.parent,u32(refs.size()));
            if(added)refs.push_back(plan.at(l.parent).image.get());
            l.parent=slot->second;
            if(e.type==Layers)layers.push_back({l.parent,l.x,l.y,l.w,l.h});
        }
        *p=e.type==Tiles?mosaic(e.w,e.h,parts,refs):compose(e.w,e.h,layers,refs);
        size_t at=0;
        for(u32 k:e.ids){
            auto d=block(k);require(d.size()<=p->rgb.size()-at);
            for(auto x:d)p->rgb[at++]+=x;
        }
        require(!at||at==p->rgb.size());
    }
    require(p->w==e.w&&p->h==e.h&&sha(p->rgb)==e.pixels,"像素校验失败："+e.name);
    return p;
}

std::shared_ptr<Picture> Archive::pixels(u32 id){
    auto hit=cache.images.find(id);
    if(hit!=cache.images.end())return hit->second;
    // Index validation guarantees parent < child. Visit consumers in
    // descending order so the first one to name a parent is its last user.
    // A shared ancestor is reconstructed at most once, even on FIFO misses.
    Plan plan;
    plan.try_emplace(id);
    u64 held=0,work=0;
    for(auto it=plan.rbegin();it!=plan.rend();++it){
        const auto k=it->first;
        auto found=cache.images.find(k);
        if(found!=cache.images.end()){
            it->second.image=found->second;
            held+=found->second->rgb.size();
            cache.drop(k);
            continue;
        }
        const auto& e=rows.at(k);
        if(k!=id){
            require(u64(e.w)*e.h<=cacheCap/3,"图层工作集太大");
            work+=u64(e.w)*e.h;
            // At most one cache window of new ancestors per level.
            require(work<=maxDepth*(cacheCap/3),"图层依赖计算超出限制");
        }
        for(const auto& part:e.layers)
            if(plan.try_emplace(part.parent).second)it->second.release.push_back(part.parent);
    }
    // Pinned images and expendable FIFO entries share the same allowance.
    // The current output and its codec scratch space have a separate
    // reservation. Release parents only after the last consumer finishes.
    const auto budget=shlimit::budgetBytes();
    for(auto& [k,node]:plan){
        if(node.image)continue;
        const auto& e=rows[k];
        const auto area=u64(e.w)*e.h, reserve=shlimit::estimate(area,e.size);
        if(reserve>budget)fail(shlimit::reason(e.w,e.h,e.size));
        require(held<=budget-reserve,"图层依赖超出可用内存预算");
        auto next=held;
        for(auto parent:node.release)next-=plan.at(parent).image->rgb.size();
        if(k!=id)next+=area*3;
        require(next<=cacheCap,"图层工作集太大");
        cache.trim(std::min<u64>(cacheCap-held,budget-reserve-held));
        node.image=reconstruct(e,plan);
        for(auto parent:node.release)cache.keep(parent,std::move(plan.at(parent).image));
        held=next;
        cache.trim(cacheCap-held);
    }
    auto result=std::move(plan.at(id).image);
    cache.keep(id,result);
    return result;
}

void Archive::extract(u32 id,Output* output,bool independent,unsigned blockWidth){
    const Entry& e=rows[id];
    if(e.type==Alias){extract(e.link,output,independent,blockWidth);return;}
    if(e.type==Dir)return;
    if(e.type==Extended)checkMemory(e.w,e.h,e.size);
    SHA sum;u64 len=0;
    auto emit=[&](const Bytes& b){sum.add(b);len+=b.size();if(output)output->write(b);};
    if(e.image()){
        auto p=independent?reconstruct(e,Plan{}):pixels(id);
        if(e.recipe.empty())emit(!e.composite()?payload(e):encode(*p));
        else if(e.recipe[0]=='B')emit(bmpRestore(*p,e.recipe));
        else emit(restore(*p,e.recipe));
    }else{
        if(e.type==JpegGrid){
            std::map<u32,Bytes> originals;
            vector<const Bytes*> parents;
            for(auto& l:e.layers){
                auto [it,fresh]=originals.try_emplace(l.parent);
                if(fresh){
                    const Entry& parent=rows.at(l.parent);
                    it->second=readJpg(payload(parent),parent);
                    require(sha(it->second)==parent.hash,"JPEG 母图校验失败");
                }
                parents.push_back(&it->second);
            }
            emit(jpegGridRestore(payload(e),parents,e.size));
        }else if(e.type==Jpeg)emit(readJpg(payload(e),e));
        else if(e.type==Extended)emit(readExtended(payload(e),e));
        else if(blockWidth>1){
            // Read/hash/inflate multiple independent blocks, but feed the
            // whole-file SHA and output in exact source order. A bounded
            // window avoids materializing the entire ordinary file.
            std::deque<std::future<Bytes>> ready;
            auto drain=[&]{
                emit(ready.front().get());ready.pop_front();
                progress.step(id,e.name,output?"写入文件":"校验数据块",.95*double(len)/double(e.size));
            };
            for(u32 blockId:e.ids){
                if(ready.size()>=blockWidth)drain();
                ready.emplace_back(std::async(std::launch::async,[this,blockId]{return block(blockId);}));
            }
            while(!ready.empty())drain();
        }else for(u32 blockId:e.ids){
            emit(block(blockId));
            progress.step(id,e.name,output?"写入文件":"校验数据块",.95*double(len)/double(e.size));
        }
    }
    require(len==e.size&&sum.end()==e.hash,"原文件字节校验失败："+e.name);
}

size_t Archive::unpack(fs::path destination,string selection,unsigned jobs,bool nested){
    const bool verify=destination.empty();
    if(!verify && destination.filename().empty() && destination!=destination.root_path())
        destination=destination.parent_path();
    if(!selection.empty()){
        // The index always uses '/'. Also accept Windows-style selectors.
        std::replace(selection.begin(),selection.end(),'\\','/');
        const auto last=selection.find_last_not_of('/');
        require(last!=string::npos,"找不到指定条目");
        selection.resize(last+1);
    }
    const auto prefix=selection+"/";
    auto selected=[&](const Entry& e){
        return selection.empty()||e.name==selection||e.name.rfind(prefix,0)==0;
    };
    progress.reserve(rows.size(),98);
    for(size_t i=0;i<rows.size();++i){
        const auto& item=rows[i];
        if(item.type!=Dir&&selected(item)){
            double weight=double(item.w)*item.h*(!item.recipe.empty()&&item.recipe[0]=='W'?20.:3.);
            progress.add(i,std::max(double(item.size),weight));
        }
    }
    progress.phase(1,verify?"准备校验":"准备解压");
    std::unique_ptr<Stage> staging;
    if(!verify)staging=std::make_unique<Stage>(destination);
    bool found=false;
    // A leaf image has no future pixel consumer, so reconstruct it
    // without touching the shared FIFO. Aliases to independent leaves
    // can decode directly; only actual layer parents need the cache path.
    vector<bool> referenced(rows.size());
    for(const auto& e:rows){
        for(const auto& layer:e.layers)referenced[layer.parent]=true;
    }
    std::mutex finishGate; // Stage's Windows read-only file list is mutable.
    auto write=[&](u32 id,bool independent,const Bytes* ready=nullptr,unsigned blockWidth=1){
        const auto& e=rows[id];
        CodecProgress hook([&](const char* stage,double f){
            progress.step(id,e.name,stage,.02+.9*f);
        });
        auto finish=[&](Output* fd){
            if(!ready){extract(id,fd,independent,blockWidth);return;}
            require(ready->size()==e.size&&sha(*ready)==e.hash,"重建文件校验失败："+e.name);
            if(fd)fd->write(*ready);
        };
        if(verify)finish(nullptr);
        else{
            const auto path=staging->child(e.name);
            Output out(path);
            finish(&out);
            std::lock_guard<std::mutex> lock(finishGate);
            staging->finishFile(out,path,e.mode);
        }
        progress.step(id,e.name,verify?"校验通过":"文件已还原",1);
    };
    // Declared after staging and the callback: destruction joins every
    // worker before either can disappear, including on corrupt archives.
    ParallelWork work(jobs>1?jobs:0);
    // Every child follows its directory. For a partial extraction build
    // only its directory ancestors, never output image dependencies.
    std::set<string> made;
    size_t count=0;
    for(u32 i=0;i<rows.size();i++){
        const auto& e=rows[i];
        if(!selected(e))continue;
        found=true;
        if(!verify){
            string prefix;
            size_t start=0;
            while(start<e.name.size()){
                auto end=e.name.find('/',start);
                if(end==string::npos&&e.type!=Dir)break;
                prefix=e.name.substr(0,end);
                if(made.insert(prefix).second)staging->makeDirectory(prefix);
                if(end==string::npos)break;
                start=end+1;
            }
        }
        if(e.type==Dir)continue;
        ++count;
        progress.step(i,e.name,verify?"校验文件":e.composite()?"重建图层":"还原文件",.02);
        const u32 targetId=e.type==Alias?e.link:i;
        const auto& target=rows[targetId];
        const bool leaf=target.image()&&!target.composite()&&!referenced[targetId];
        const bool plain=target.type==Plain;
        // Exact JPEG/IMG1 records restore locally without a pixel-cache
        // dependency. JPEG grids keep their original dependent path.
        const bool independentRecord=leaf||target.type==Jpeg||target.type==Extended;
        const u64 budget=shlimit::budgetBytes();
        u64 reserve=plain?4*blockCap:shlimit::estimate(u64(target.w)*target.h,target.size);
        // Index validation bounds payloads, but a hostile stream can be
        // much larger than its declared output. Include actual block
        // lengths in independent reservations as well as the canvas.
        if(independentRecord)for(u32 k:target.ids)reserve+=blocks[k].size;
        if(target.image()||target.type==Extended)checkMemory(target.w,target.h,target.size);
        // For a single large file use block-level parallel work instead
        // of occupying one file worker with a long serial block loop.
        const unsigned blockWidth=unsigned(std::min<u64>(jobs,budget/(4*blockCap)));
        if(plain&&blockWidth>1&&target.ids.size()>=2*blockWidth){
            work.wait();cache.trim(0);
            write(i,false,nullptr,blockWidth);
        }else if(jobs>1&&(plain||independentRecord)&&reserve<=budget){
            // No worker touches cache. Dropping unneeded cached frames
            // on the owner thread leaves room for actual queued work.
            cache.trim(size_t(std::min<u64>(cacheCap,budget-reserve)));
            const unsigned parallel=leaf&&!target.recipe.empty()&&target.recipe[0]=='W'?std::min(jobs,3u):jobs;
            work.submit(reserve,budget-cache.used,parallel,[&,i,leaf]{
                codecThreadCap=perFileThreads(jobs);
                write(i,leaf);
            });
        }else{
            // Dependency reconstruction may need much larger ancestors.
            // Never overlap it with independent memory reservations.
            work.wait();
            if(jobs>1&&e.image()&&!e.recipe.empty()&&e.recipe[0]!='B'&&reserve<=budget){
                // Retain the original asynchronous container recovery
                // for layers/parents, but never decode shared cache
                // entries from a worker.
                auto image=pixels(i);
                cache.trim(size_t(std::min<u64>(cacheCap,budget-reserve)));
                work.submit(reserve,budget-cache.used,jobs,[&,i,image]{
                    CodecProgress hook([&](const char* stage,double f){
                        progress.step(i,rows[i].name,stage,.1+.85*f);
                    });
                    auto result=restore(*image,rows[i].recipe);
                    write(i,false,&result);
                });
            }else write(i,false);
        }
    }
    work.wait();
    require(found||selection.empty(),"找不到指定条目");
    progress.phase(99,verify?"完成校验":"保存文件");
    if(staging){
        // Parent entries precede every child, including the ancestors
        // created for a partial extraction. Finish all writes first.
        try{
            for(auto it=rows.rbegin();it!=rows.rend();++it)
                if(it->type==Dir&&made.count(it->name))
                    require(staging->directoryMode(it->name,it->mode),
                            "目录权限写入失败："+it->name);
            staging->commit(staging->dir);
        }catch(...){
            // A failed publication must still be able to remove read-only trees.
            for(const auto& e:rows)if(e.type==Dir&&made.count(e.name))
                staging->directoryMode(e.name,0700);
            throw;
        }
    }
    if(!nested)progress.phase(100,verify?"校验通过":"解压完成");
    return count;
}
}
