#pragma once
#include "../runtime/types.hpp"
#include "../runtime/png_layout.cuh"
#include <optional>

namespace mica::gsc::tiff {
// Conservative native TIFF admission: classic, single IFD, 8-bit chunky
// uncompressed strips. Everything else is opaque source data, not a failed
// image recovery. Bound both parser allocations and the existing gray byte
// coder's size. File structure outside the strip bytes stays opaque.
constexpr size_t maxSource=96u<<20, maxRaster=64u<<20;
constexpr U maxStrips=32768, maxTags=4096;
constexpr U copyBytes=16u<<10;
struct Strip { U offset,bytes; };
struct Range { U offset,bytes; };
struct Layout {
    U width=0,height=0,channels=0,raster=0;
    bool bigEndian=false;
    std::vector<Strip> strips; // logical scanline order; physical offsets may be unordered
    static Layout read(const Byte* input,size_t size);
};

inline bool signature(const Byte* p,size_t n) {
    return p&&n>=4&&(!std::memcmp(p,"II\x2a\0",4)||!std::memcmp(p,"MM\0\x2a",4));
}
namespace detail {
struct Tag {
    U id,type,count,at,bytes;
};
class Reader {
    const Byte* p;
    size_t size;
    bool be;
    std::vector<U> visited;
    size_t tagCount=0;
public:
    std::vector<Range> metadata;
    Reader(const Byte* input,size_t bytes,bool big):p(input),size(bytes),be(big) {
        range(0,8);
    }
    void range(Wide at,Wide n) {
        check(at<=size&&n<=size-at,"Invalid TIFF metadata bounds");
        if(n){
            check(metadata.size()<65536,"Too many TIFF metadata ranges");
            metadata.push_back({U(at),U(n)});
        }
    }
    U shortAt(size_t at) const {
        check(at<=size&&size-at>=2,"Truncated TIFF SHORT");
        return be?U(p[at])<<8|p[at+1]:U(p[at+1])<<8|p[at];
    }
    U longAt(size_t at) const {
        check(at<=size&&size-at>=4,"Truncated TIFF LONG");
        return be?(U(p[at])<<24|U(p[at+1])<<16|U(p[at+2])<<8|p[at+3]):
                  (U(p[at+3])<<24|U(p[at+2])<<16|U(p[at+1])<<8|p[at]);
    }
    static U typeSize(U type) {
        switch(type) {
            case 1:case 2:case 6:case 7:return 1;
            case 3:case 8:return 2;
            case 4:case 9:case 11:case 13:return 4;
            case 5:case 10:case 12:return 8;
            default:throw Error("Unsupported TIFF field type");
        }
    }
    U value(const Tag& t,size_t index=0) const {
        check(index<t.count,"Invalid TIFF tag count");
        if(t.type==3)return shortAt(t.at+2*index);
        if(t.type==4||t.type==13)return longAt(t.at+4*index);
        throw Error("Unsupported TIFF integer field");
    }
    static const Tag* find(const std::vector<Tag>& tags,U id) {
        auto it=std::lower_bound(tags.begin(),tags.end(),id,[](const Tag& t,U key){return t.id<key;});
        return it!=tags.end()&&it->id==id?&*it:nullptr;
    }
    U scalar(const std::vector<Tag>& tags,U id,std::optional<U> fallback={}) const {
        if(const auto* t=find(tags,id)) {
            check(t->count==1&&(t->type==3||t->type==4),"Invalid TIFF scalar");
            return value(*t);
        }
        check(bool(fallback),"Missing required TIFF tag");
        return *fallback;
    }
    std::vector<Tag> ifd(U at,unsigned depth=0) {
        check(depth<=4&&at>=8&&!(at&1u)&&
              std::find(visited.begin(),visited.end(),at)==visited.end(),"Invalid TIFF IFD chain");
        visited.push_back(at);
        const U count=shortAt(at);
        check(count&&count<=maxTags&&tagCount<=maxTags-count,"Too many TIFF tags");
        tagCount+=count;
        const Wide end=Wide(at)+2+12*Wide(count);
        range(at,2+12*Wide(count)+4);
        // Multiple primary images are kept byte-exact via the ordinary path.
        // Likewise refuse nested thumbnail chains not explicitly described.
        check(!longAt(size_t(end)),"Native TIFF multi-page IFD is unsupported");
        std::vector<Tag> tags;tags.reserve(count);
        for(U i=0;i<count;++i) {
            const U e=at+2+12*i;
            const U id=shortAt(e),type=shortAt(e+2),num=longAt(e+4);
            const Wide bytes=Wide(num)*typeSize(type);
            check(num&&bytes<=size,"Invalid TIFF field length");
            const U data=bytes<=4?e+8:longAt(e+8);
            if(bytes>4) {
                check(data>=8,"Invalid TIFF external field offset");
                range(data,bytes);
            }
            tags.push_back({id,type,num,data,U(bytes)});
        }
        std::sort(tags.begin(),tags.end(),[](const Tag& a,const Tag& b){return a.id<b.id;});
        for(size_t i=1;i<tags.size();++i)check(tags[i-1].id!=tags[i].id,"Duplicate TIFF tag");
        check(!find(tags,330),"Native TIFF SubIFDs are unsupported");
        for(U id=322;id<=325;++id)check(!find(tags,id),"Native tiled TIFF is unsupported");
        if(depth)check(!find(tags,273)&&!find(tags,279),"Native TIFF secondary raster is unsupported");
        for(U id:{34665u,34853u,40965u})if(const auto* child=find(tags,id)){
            check(child->count==1&&(child->type==4||child->type==13),"Invalid TIFF metadata IFD pointer");
            (void)ifd(value(*child),depth+1);
        }
        for(const auto& t:tags)if(t.type==13)
            check(t.id==34665||t.id==34853||t.id==40965,"Unknown TIFF IFD pointer");
        // EXIF JPEG thumbnail is opaque metadata, including its own bytes.
        const auto* thumb=find(tags,513);const auto* thumbBytes=find(tags,514);
        if(thumb||thumbBytes) {
            check(thumb&&thumbBytes,"Incomplete TIFF thumbnail pointer");
            const U start=scalar(tags,513),n=scalar(tags,514);
            check(start>=8&&n,"Invalid TIFF thumbnail");
            range(start,n);
        }
        // Free offsets/lengths are another external range declaration.
        const auto* freeAt=find(tags,288);const auto* freeBytes=find(tags,289);
        if(freeAt||freeBytes) {
            check(freeAt&&freeBytes&&freeAt->count==freeBytes->count&&freeAt->count<=maxStrips,
                  "Invalid TIFF free ranges");
            for(U i=0;i<freeAt->count;++i)range(value(*freeAt,i),value(*freeBytes,i));
        }
        return tags;
    }
};

inline std::vector<U> physicalOrder(const std::vector<Strip>& strips,U original,U raster) {
    check(original>=8&&original<=maxSource&&raster&&raster<=maxRaster&&raster<original&&
          !strips.empty()&&strips.size()<=maxStrips,"Invalid TIFF strip limits");
    std::vector<U> order;order.reserve(strips.size());
    Wide total=0;
    for(U i=0;i<strips.size();++i){
        const auto& s=strips[i];
        check(s.offset>=8&&s.offset<=original&&s.bytes&&s.bytes<=original-s.offset,
              "Invalid TIFF strip bounds");
        total+=s.bytes;order.push_back(i);
    }
    check(total==raster,"Invalid TIFF strip byte total");
    std::sort(order.begin(),order.end(),[&](U a,U b){return strips[a].offset<strips[b].offset;});
    U end=8;
    for(U i:order){const auto& s=strips[i];check(s.offset>=end,"Overlapping TIFF strips");end=s.offset+s.bytes;}
    return order;
}
inline void noMetadataOverlap(const Layout& l,const std::vector<U>& order,std::vector<Range> metadata) {
    std::sort(metadata.begin(),metadata.end(),[](const Range& a,const Range& b){return a.offset<b.offset;});
    size_t i=0;
    for(U j:order){
        const auto& s=l.strips[j];
        while(i<metadata.size()&&Wide(metadata[i].offset)+metadata[i].bytes<=s.offset)++i;
        check(i==metadata.size()||metadata[i].offset>=Wide(s.offset)+s.bytes,"TIFF strip overlaps metadata");
    }
}
}

inline Layout Layout::read(const Byte* input,size_t size) {
    check(signature(input,size)&&size>=8&&size<=maxSource,"Unsupported native classic TIFF");
    Layout l;l.bigEndian=input[0]=='M';
    detail::Reader r(input,size,l.bigEndian);
    const auto tags=r.ifd(r.longAt(4));
    l.width=r.scalar(tags,256);l.height=r.scalar(tags,257);l.channels=r.scalar(tags,277,1);
    check(l.width&&l.width<=32768&&l.height&&l.height<=32768&&
          (l.channels==1||l.channels==3||l.channels==4),"Unsupported TIFF geometry or channels");
    const Wide raster=Wide(l.width)*l.height*l.channels;
    check(raster<=maxRaster&&raster<size,"Native TIFF raster exceeds source/budget");
    l.raster=U(raster);
    const U color=r.scalar(tags,262);
    check((l.channels==1?(color==0||color==1):color==2)&&r.scalar(tags,259,1)==1&&
          r.scalar(tags,284,1)==1&&r.scalar(tags,317,1)==1&&r.scalar(tags,266,1)==1,
          "Unsupported TIFF compression, photometric type, planar order, or predictor");
    const auto* bits=r.find(tags,258);
    check(bits&&bits->type==3&&bits->count==l.channels,"Unsupported TIFF bits per sample");
    for(U i=0;i<l.channels;++i)check(r.value(*bits,i)==8,"Native TIFF needs 8-bit samples");
    if(const auto* fmt=r.find(tags,339)){
        check(fmt->type==3&&fmt->count==l.channels,"Invalid TIFF sample format");
        for(U i=0;i<l.channels;++i)check(r.value(*fmt,i)==1,"Unsupported TIFF sample format");
    }
    if(const auto* extras=r.find(tags,338)){
        check(l.channels==4&&extras->type==3&&extras->count==1&&r.value(*extras)<=2,"Unsupported TIFF extra samples");
    }
    const U rows=r.scalar(tags,278,UINT32_MAX);
    check(rows,"Invalid TIFF rows per strip");
    const U n=U((Wide(l.height)+rows-1)/rows);
    check(n&&n<=maxStrips,"Too many TIFF strips");
    const auto* offsets=r.find(tags,273);const auto* counts=r.find(tags,279);
    check(offsets&&counts&&offsets->count==n&&counts->count==n&&
          (offsets->type==3||offsets->type==4)&&(counts->type==3||counts->type==4),
          "Invalid TIFF strip arrays");
    l.strips.reserve(n);
    U remaining=l.height;
    for(U i=0;i<n;++i){
        const U take=std::min(remaining,rows);
        const U bytes=r.value(*counts,i);
        check(bytes==Wide(take)*l.width*l.channels,"TIFF strip padding or length unsupported");
        l.strips.push_back({r.value(*offsets,i),bytes});remaining-=take;
    }
    check(!remaining,"Invalid TIFF row coverage");
    const auto order=detail::physicalOrder(l.strips,U(size),l.raster);
    detail::noMetadataOverlap(l,order,std::move(r.metadata));
    return l;
}

using mica_png::Span;
inline void spans(std::vector<Span>& out,U source,U dest,U n,U raster) {
    // Split into small independent workgroups even if TIFF has one huge strip.
    while(n){
        const U chunk=std::min(n,copyBytes);
        out.push_back({source,dest,chunk,raster});source+=chunk;dest+=chunk;n-=chunk;
    }
}
struct Plan {
    Layout layout;
    Bytes shell;
    std::vector<Span> gather;
};
inline Plan prepare(const Bytes& input,Layout layout) {
    Plan p;p.layout=std::move(layout);
    const auto& l=p.layout;
    auto order=detail::physicalOrder(l.strips,U(input.size()),l.raster);
    U file=0,logical=0;
    p.shell.reserve(input.size()-l.raster);
    for(U i:order){
        const auto& s=l.strips[i];
        p.shell.insert(p.shell.end(),input.begin()+file,input.begin()+s.offset);
        file=s.offset+s.bytes;
    }
    p.shell.insert(p.shell.end(),input.begin()+file,input.end());
    for(const auto& s:l.strips){spans(p.gather,s.offset,logical,s.bytes,0);logical+=s.bytes;}
    check(p.shell.size()+logical==input.size(),"TIFF shell coverage mismatch");
    return p;
}
inline Plan prepare(const Bytes& input) {return prepare(input,Layout::read(input.data(),input.size()));}
inline std::vector<Span> assemble(const std::vector<Strip>& strips,U original,U raster) {
    const auto order=detail::physicalOrder(strips,original,raster);
    std::vector<U> positions;positions.reserve(strips.size());
    U logical=0;
    for(const auto& s:strips){positions.push_back(logical);logical+=s.bytes;}
    std::vector<Span> result;
    U file=0,shell=0;
    for(U i:order){
        const auto& s=strips[i];
        const U gap=s.offset-file;
        spans(result,shell,file,gap,0);shell+=gap;
        spans(result,positions[i],s.offset,s.bytes,1);
        file=s.offset+s.bytes;
    }
    spans(result,shell,file,original-file,0);shell+=original-file;
    check(shell+raster==original,"TIFF replay coverage mismatch");
    return result;
}
inline bool same(const Layout& a,const Layout& b) {
    if(a.width!=b.width||a.height!=b.height||a.channels!=b.channels||a.raster!=b.raster||
       a.bigEndian!=b.bigEndian||a.strips.size()!=b.strips.size())return false;
    for(size_t i=0;i<a.strips.size();++i)
        if(a.strips[i].offset!=b.strips[i].offset||a.strips[i].bytes!=b.strips[i].bytes)return false;
    return true;
}
}

