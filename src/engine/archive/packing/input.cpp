#include "input.hpp"
#include "../container/image_records.hpp"
#include "../formats/formats.hpp"
#include "../../image/input/convert.hpp"
#include "../container/progress.hpp"
#include "../formats/jpeg_exact.hpp"
#include "../../common/codec_progress.hpp"
#include "../../common/file_io.hpp"
#include <webp/decode.h>
#include <algorithm>
#include <cstring>
#include <fstream>
#include <new>
#include <utility>

namespace shp {
void scan(const fs::path& p,const string& name,vector<Input>& files,const Options& opt){
    // Finder creates these lazily. Never delete them or filter old archives.
    auto leaf=p.filename().u8string();
    for(char& c:leaf)if(c>='A'&&c<='Z')c+=32;
    if(leaf==".ds_store"&&!fs::is_directory(fs::symlink_status(p)))return;
    const auto s=fs::symlink_status(p);
    require(!fs::is_symlink(s),"不跟随符号链接："+p.u8string());
    require(files.size()<entryCap,"文件数超出上限");
    Input f;f.file=p;f.row.name=name;f.row.mode=shfile::sourceMode(p,s);
    if(!name.empty())checkPath(name);
    if(fs::is_directory(s)){
        if(!name.empty()){f.row.type=Dir;files.push_back(f);}
        for(const auto& sub:fs::directory_iterator(p))
            scan(sub.path(),(name.empty()?name:name+"/")+sub.path().filename().u8string(),files,opt);
        return;
    }
    require(fs::is_regular_file(s)&&!name.empty(),"只支持普通文件和目录："+p.u8string());
    f.row.size=fs::file_size(p);
    f.recognized=!opt.fast&&canConvert(name);
    // Fast packs are compatible with earlier readers even if one of the
    // input files happens to be a newer JXL1 or WBP1 stream.
    if(!opt.fast&&f.row.size>=25&&f.row.size<=imageCap){
        std::ifstream in(p,std::ios::binary);
        auto b=readN(in,std::min<u64>(f.row.size,40));
        if(rootKind(b)!=Plain){
            f.native=true;f.area=u64(le(&b[8]))*le(&b[12]);
        }else if(f.recognized&&b[0]==255&&b[1]==216&&b[2]==255){
            f.jpeg=true;
            f.area=jpegFrameArea(in,f.row.size);
        }else if(f.recognized&&b.size()>=26&&b[0]=='B'&&b[1]=='M'){
            const auto dib=le(&b[14]);
            u32 w=0,h=0;
            if(dib==12){ // BITMAPCOREHEADER uses unsigned 16-bit sizes.
                w=b[18]|u32(b[19])<<8;
                h=b[20]|u32(b[21])<<8;
            }else if(dib>=40&&dib<=f.row.size-14){
                w=le(&b[18]);
                const auto raw=le(&b[22]);
                h=(raw&0x80000000u)?0u-raw:raw; // negative for top-down BMP
            }
            if(validPixels(w,h))f.area=u64(w)*h;
        }else if(f.recognized&&!std::memcmp(b.data(),"\211PNG\r\n\032\n",8)){
            f.area=u64(__builtin_bswap32(le(&b[16])))*__builtin_bswap32(le(&b[20]));
        }else if(f.recognized&&!std::memcmp(b.data(),"RIFF",4)&&!std::memcmp(&b[8],"WEBP",4)){
            int w=0,h=0;
            if(WebPGetInfo(b.data(),b.size(),&w,&h)&&validPixels(w,h))f.area=u64(w)*h;
        }
        if(f.area>shlimit::maxPixels)f.area=0;
        f.knownArea=f.area!=0;
    }
    if(f.recognized&&!f.area&&f.row.size&&f.row.size<=imageCap)
        f.area=std::min<u64>(shlimit::maxPixels,f.row.size*4);
    files.push_back(std::move(f));
}

namespace {
// Small samples only nominate an arrangement. The original JPEG coefficients,
// tables and image headers must reproduce the complete target before reuse.
using Swatch=std::array<uint8_t,3*12*12>;
Swatch sample(const RasterData& im,u32 cols,u32 index){
    Swatch s{};
    const u32 w=im.w/cols,h=im.h/cols;
    for(u32 y=0;y<12;y++)for(u32 x=0;x<12;x++){
        u32 a=index%cols*w+(2*x+1)*w/24,b=index/cols*h+(2*y+1)*h/24;
        std::memcpy(s.data()+3*(12*y+x),im.rgba.data()+4*(b*im.w+a),3);
    }
    return s;
}
}

Loaded loadPic(const Input& f,size_t id,bool force,Bytes source,
               Clock::time_point until){
    const auto& name=f.row.name;
    progress.step(id,name,"读取图片",.015);
    Loaded a;
    if(!source.empty())a.file=std::move(source);
    else{
        std::ifstream input(shfile::inputPath(f.file),std::ios::binary);
        a.file=readN(input,f.row.size);require(input.peek()==EOF,"打包时源文件大小改变");
    }
    // Rebuilding VP8L means running an expensive encoder on every extraction.
    // Keep these container bytes directly in speed-aware modes.
    if(!force&&until==Clock::time_point::min()&&a.file.size()>=12&&!memcmp(a.file.data(),"RIFF",4)&&!memcmp(a.file.data()+8,"WEBP",4)){
        a.retain=true;return a;
    }
    a.p=std::make_shared<Picture>();
    progress.step(id,name,"分析图片",.04,true);
    CodecProgress hook([&](const char* stage,double fraction){
        progress.step(id,name,stage,.06+.53*fraction);
    });
    if(f.native){
        const auto width=le(&a.file[8]),height=le(&a.file[12]);
        if(!shlimit::fits(width,height,a.file.size())){
            a.p.reset();a.reason=shlimit::reason(width,height,a.file.size());
        }else if(!readImage(a.file,*a.p)){a.p.reset();a.reason="非受支持的 SHC 码流";}
    }else{
        // Use the exact same acceptance and pixel interpretation as shc pack.
        // A file-specific byte recipe may only be selected after this check.
        RasterData raw;
        if(!imagePixels(a.file,name,raw,a.reason)){
            a.p.reset();
        }else if(f.jpeg&&jpegDimensions(a.file,a.w,a.h)&&packJpeg(a.file,a.packedJpeg,true)){
            require(a.w==raw.w&&a.h==raw.h,"JPEG 画布不一致");
            a.thumbnail=sample(raw,1,0);
            if(a.w%3==0&&a.h%3==0)for(u32 i=0;i<9;i++)a.panels.push_back(sample(raw,3,i));
            a.p.reset();
        }else if(identify(a.file,*a.p,a.recipe,force?Clock::time_point::max():until,force?nullptr:&raw.rgba)||
                 bmpRecipe(a.file,*a.p,a.recipe)){
            require(raw.w==a.p->w&&raw.h==a.p->h,"图片配方尺寸不一致");
            // PNG can consume these exact RGB samples and prove them against
            // each filtered scanline. Other readers still compare both copies.
            for(size_t k=0,j=0;k<raw.rgba.size();k+=4,j+=3)
                if(std::memcmp(a.p->rgb.data()+j,raw.rgba.data()+k,3))fail("配方像素与单图程序不一致");
        }else{
            if(!force){a.p.reset();a.retain=true;return a;}
            // Some formats, such as progressive JPEG and palette PNG, need
            // exact container data in addition to the reconstructed RGB.
            require(validPixels(raw.w,raw.h)&&raw.rgba.size()==u64(raw.w)*raw.h*4);
            a.extended=true;
            a.p->w=raw.w;a.p->h=raw.h;a.p->rgb.resize(size_t(raw.w)*raw.h*3);
            bool transparent=false;
            for(size_t k=0,j=0;k<raw.rgba.size();k+=4,j+=3){
                std::memcpy(a.p->rgb.data()+j,raw.rgba.data()+k,3);
                transparent|=raw.rgba[k+3]!=255;
            }
            if(transparent){
                a.alpha.resize(size_t(raw.w)*raw.h);
                for(size_t k=0;k<a.alpha.size();k++)a.alpha[k]=raw.rgba[k*4+3];
            }
        }
    }
    progress.step(id,name,"准备写入",.60);
    return a;
}
// A recognized image can still be too large for this host. Avoid loading
// the whole source just to discover that it can only be stored as blocks.
// Unknown dimensions still need a probe if the minimum allocation fits.
Loaded preparePicture(const Input& f,size_t id,bool force){
    if((f.knownArea?f.area:1)<=shlimit::pixelLimit(f.row.size)){
        try{return loadPic(f,id,force);}
        catch(const std::bad_alloc&){ /* retry from the beginning in blocks */ }
    }
    Loaded a;
    a.stream=true;
    a.reason="图片超出可用内存，按普通文件分块保存";
    return a;
}
}
