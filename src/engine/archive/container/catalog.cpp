#include "reader.hpp"
#include "image_records.hpp"
#include "../../image/input/convert.hpp"
#include <algorithm>
#include <cstring>

namespace shp {
string Archive::kind(const Entry& e)const{
    if(e.type==Dir)return "dir";
    if(e.type==Jpeg)return "SHC-JPG1";
    if(e.type==JpegGrid)return "SHC-JGR1";
    if(e.type==Extended)return "SHC-IMG1";
    if(e.image()&&!e.composite()&&!e.recipe.empty()&&e.recipe[0]=='A')return "SHC-RGBA";
    if(e.image()&&!e.composite())return string("SHC-")+tagFor(e.type);
    if(e.type==Alias)return "alias";
    if(e.type==Layers)return "layers";
    if(e.type==Tiles)return "tiles";
    for(u32 id:e.ids)if(blocks[id].packed<blocks[id].size)return "zstd";
    return "store";
}

// Display-only header probes for legacy archives. Never read a whole
// picture to populate the table. Decoding still verifies all hashes.
Bytes Archive::peek(const Entry& e,u64 pos,size_t want){
    Bytes out;
    for(auto id:e.ids){
        const auto& b=blocks[id];
        if(pos>=b.size){pos-=b.size;continue;}
        if(b.size!=b.packed)return {}; // no probe for compressed blocks
        const auto length=std::min<size_t>(b.size-pos,want-out.size());
        in.seekg(b.offset+pos);
        append(out,readN(in,length));pos=0;
        if(out.size()==want)break;
    }
    return out;
}

Details Archive::describe(const Entry& e){
    Details d;
    if(e.image()&&!e.composite())d.codec=tagFor(e.type);
    else if(e.type==Jpeg)d.codec="JER1";
    else if(e.type==Extended){
        auto prefix=peek(e,0,24);
        if(prefix.size()!=24||memcmp(prefix.data(),"IMG1",4))return {};
        auto n=le(&prefix[16]);
        if(n<29||n>imageCap)return {};
        auto next=peek(e,u64(20)+n,4);
        if(next.size()!=4)return {};
        auto a=le(next.data());
        u64 total=0;
        for(auto id:e.ids)total+=blocks[id].size;
        if(total<=u64(36)+n+a||a>alphaCap)return {};
        d.codec=string(prefix.begin()+20,prefix.end());
        if(!knownTag(d.codec))return {};
        d.colors=n;d.alpha=a;d.repair=total-36-n-a;
    }else if(e.type==Plain&&e.size>=33&&canConvert(e.name)){
        auto sig=peek(e,0,24);
        if(sig.size()==24&&!memcmp(sig.data(),"\211PNG\r\n\032\n",8)&&!memcmp(&sig[12],"IHDR",4)){
            auto w=__builtin_bswap32(le(&sig[16])),h=__builtin_bswap32(le(&sig[20]));
            if(w&&h){d.pngW=w;d.pngH=h;}
        }
    }
    if(d.codec=="JXL1"){
        auto effort=peek(e,e.type==Extended?24:4,4);
        if(effort.size()==4){
            const auto value=le(effort.data());
            if(value==1||value==3||value==7)d.jxlEffort=value;
        }
    }
    return d;
}

DirectoryInfo visitDirectory(const fs::path& source,
    const std::function<void(const DirectoryInfo&)>& begin,
    const std::function<void(const EntryView&,const Details&)>& entry){
    Archive archive(source);
    DirectoryInfo info{archive.original,archive.packed,archive.blocks.size(),archive.rows.size()};
    begin(info);
    for(u32 i=0;i<archive.rows.size();++i){
        const auto& e=archive.rows[i];
        const auto details=archive.describe(e);
        EntryView view{i,e.name,e.size,e.stored,e.w,e.h,e.depth,e.hash,
                       e.type==Alias?std::optional<u32>(e.link):std::nullopt,e.layers,archive.kind(e)};
        entry(view,details);
    }
    return info;
}
}
