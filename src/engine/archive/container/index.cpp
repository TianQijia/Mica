// SHPACK1: individually addressable files, independently checksummed blocks,
// a topologically ordered picture graph and an index at the end of the file.
#include "index.hpp"
#include <algorithm>
#include <map>
#include <stdexcept>
#include <utility>
#include <zlib.h>
#include <zstd.h>

namespace shp {
[[noreturn]] void fail(const string &s){throw std::runtime_error(s);}
void require(bool ok,const string &s){if(!ok)fail(s);}
u32 le(const uint8_t*p){
    return p[0]|u32(p[1])<<8|u32(p[2])<<16|u32(p[3])<<24;
}
void put(Bytes& b,u32 n){for(int i=0;i<4;i++)b.push_back(uint8_t(n>>(8*i)));}
void wide(Bytes& b,u64 n){put(b,n);put(b,n>>32);}
Bytes compressBlock(const Bytes& in,int level){
    Bytes out(ZSTD_compressBound(in.size()));
    auto n=ZSTD_compress(out.data(),out.size(),in.data(),in.size(),level);
    require(!ZSTD_isError(n),"Zstd 编码失败");out.resize(n);return out;
}
Bytes inflateBlock(const Bytes& src,size_t size){
    require(ZSTD_getFrameContentSize(src.data(),src.size())==size,"Zstd 长度不符");
    Bytes b(size);size_t got=ZSTD_decompress(b.data(),size,src.data(),src.size());
    require(!ZSTD_isError(got)&&got==size,"Zstd 解码失败");return b;
}
Bytes readN(std::istream& in,size_t n){
    Bytes b(n);if(n)require(bool(in.read((char*)b.data(),n)),"文件被截断");return b;
}
void checkPath(const string& s){
    require(!s.empty()&&s.size()<=4095,"条目名长度异常");
    size_t start=0;
    for(size_t i=0;i<=s.size();i++){
        if(i==s.size()||s[i]=='/'){
            auto part=s.substr(start,i-start);
            require(!part.empty()&&part!="."&&part!=".."&&part.size()<=255,"无效路径分量");
            start=i+1;
        }else{
            unsigned c=(uint8_t)s[i];require(c>=32&&c!=127&&c!=':'&&c!='\\',"文件名含不可移植字符");
            if(c>=128){
                unsigned len=c<0xc2?0:c<0xe0?2:c<0xf0?3:c<=0xf4?4:0;
                require(len&&i+len<=s.size(),"文件名需要 UTF-8");
                u32 cp=c&((1u<<(7-len))-1);
                for(unsigned j=1;j<len;j++){unsigned k=(uint8_t)s[++i];require((k&192)==128);cp=(cp<<6)|(k&63);}
                require(cp<=0x10ffff&&!(cp>=0xd800&&cp<=0xdfff)&&(len!=3||cp>=2048)&&(len!=4||cp>=65536));
            }
        }
    }
}
bool validPixels(u32 w,u32 h){return shlimit::dimensions(w,h);}
void checkMemory(u32 w,u32 h,u64 bytes){
    if(!shlimit::fits(w,h,bytes))fail(shlimit::reason(w,h,bytes));
}
u32 crc(const uint8_t* p,size_t n){return uint32_t(crc32(0,p,uInt(n)));}

Bytes Index::serialize()const{
    Bytes b;put(b,blocks.size());
    for(auto &c:blocks){put(b,c.size);put(b,c.packed);append(b,c.hash);}
    put(b,rows.size());
    for(const auto &e:rows){
        blob(b,e.name);put(b,e.type);put(b,e.mode);wide(b,e.size);append(b,e.hash);
        if(e.type==Alias)put(b,e.link);
        if(e.type==Jpeg||e.type==Extended||e.type==JpegGrid){put(b,e.w);put(b,e.h);}
        if(e.type==JpegGrid){
            require(e.layers.size()==9);
            for(const auto &layer:e.layers)put(b,layer.parent);
        }
        if(e.image()){
            put(b,e.w);put(b,e.h);append(b,e.pixels);blob(b,e.recipe);
            put(b,e.layers.size());
            for(const auto &l:e.layers){
                put(b,l.parent);if(e.type==Tiles){put(b,l.sx);put(b,l.sy);}put(b,l.x);put(b,l.y);put(b,l.w);put(b,l.h);
            }
        }
        put(b,e.ids.size());for(auto id:e.ids)put(b,id);
        require(b.size()<=indexCap,"索引超出上限");
    }
    return b;
}
void Index::parse(const Bytes &b,u64 end){
    Reader r{b};
    const u32 count=r.word();require(count<=indexCap/40&&count<=b.size()/40);
    u64 pos=8;
    for(u32 i=0;i<count;i++){
        u32 size=r.word(),stored=r.word();
        require(size&&size<=blockCap&&stored&&stored<=size&&pos<=end&&stored<=end-pos);
        blocks.push_back({pos,size,stored,r.digest()});pos+=stored;
    }
    require(pos==end,"数据区长度不符");
    u32 files=r.word();require(files<=entryCap);
    std::map<string,Kind> known;
    vector<bool> seen(count);
    for(u32 i=0;i<files;i++){
        Entry e;
        auto name=r.bytes(4095);e.name.assign(name.begin(),name.end());checkPath(e.name);
        u32 t=r.word();require(t<=ParallelImage,"未知归档记录，请升级 Mica Archive");e.type=Kind(t);e.mode=r.word();require(e.mode<=0777);
        auto slash=e.name.rfind('/');
        if(slash!=string::npos){
            auto it=known.find(e.name.substr(0,slash));
            require(it!=known.end()&&it->second==Dir,"父目录不存在");
        }
        require(known.emplace(e.name,e.type).second,"文件名重复");
        e.size=r.big();e.hash=r.digest();
        require(e.size<=u64(INT64_MAX)-original,"文件大小溢出");original+=e.size;
        if(e.type==Dir)require(e.size==0&&e.hash==Hash{});
        if(e.type==Alias){
            e.link=r.word();require(e.link<i&&rows[e.link].type!=Alias&&rows[e.link].type!=Dir);
            require(rows[e.link].hash==e.hash&&rows[e.link].size==e.size);
        }
        if(e.type==Jpeg||e.type==Extended||e.type==JpegGrid){
            e.w=r.word();e.h=r.word();
            require(validPixels(e.w,e.h)&&e.size<=imageCap&&e.size>0);
        }
        if(e.type==JpegGrid){
            require(e.w%3==0&&e.h%3==0);
            u64 bytes=0;
            for(u32 j=0;j<9;j++){
                const auto id=r.word();
                require(id<i&&rows[id].type==Jpeg&&rows[id].w==e.w/3&&rows[id].h==e.h/3,
                        "JPEG 九宫格母图不匹配");
                bytes+=rows[id].size;
                e.layers.push_back({id,0,0,(j%3)*(e.w/3),(j/3)*(e.h/3),e.w/3,e.h/3});
            }
            require(bytes<=192*MiB);e.depth=1;
        }
        if(e.image()){
            e.w=r.word();e.h=r.word();e.pixels=r.digest();e.recipe=r.bytes(5*MiB);
            require(validPixels(e.w,e.h)&&e.size<=imageCap&&e.size>0);
            u32 n=r.word();require(n<=(e.type==Tiles?32768:maxLayers)&&(e.composite()==(n!=0)));
            u64 work=0;
            for(u32 j=0;j<n;j++){
                u32 parent=r.word(),sx=0,sy=0;
                if(t==Tiles){sx=r.word();sy=r.word();}
                Tile l{parent,sx,sy,r.word(),r.word(),r.word(),r.word()};
                require(l.parent<i&&rows[l.parent].image()&&l.w&&l.h&&l.w<=e.w&&l.h<=e.h&&
                    l.x<=e.w-l.w&&l.y<=e.h-l.h,"图层依赖或绘制范围异常");
                e.depth=std::max(e.depth,rows[l.parent].depth+1);require(e.depth<=maxDepth);
                work+=u64(l.w)*l.h;require(work<=std::max<u64>(128000000,u64(e.w)*e.h));
                e.layers.push_back(l);
            }
        }
        u32 nb=r.word();require(nb<=(b.size()-r.pos)/4);
        u64 len=0;
        for(u32 j=0;j<nb;j++){
            u32 id=r.word();require(id<count);
            e.ids.push_back(id);len+=blocks[id].size;
            if(!seen[id]){seen[id]=true;e.stored+=blocks[id].packed;}
        }
        if(e.type==Plain)require(len==e.size);
        else if(e.type==Jpeg)require(len>=49&&len<=imageCap+24);
        else if(e.type==JpegGrid)require(len>=20&&len<=4*MiB+16);
        else if(e.type==Extended)require(len>=48&&len<=2*imageCap+alphaCap+8*MiB);
        else if(e.image()&&!e.composite())require(len>=29&&len<=imageCap);
        else if(e.composite())require(len==0||len==u64(3)*e.w*e.h);
        else require(!len);
        rows.push_back(std::move(e));
    }
    require(r.pos==b.size()&&std::find(seen.begin(),seen.end(),false)==seen.end());
}
}
