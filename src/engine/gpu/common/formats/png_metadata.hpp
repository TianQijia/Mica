#pragma once
#include "../runtime/types.hpp"
#include <array>
#include <initializer_list>
#include <string_view>

// The optional, host-side GSM1 suffix never enters a GPU kernel or GSA1.
// It preserves PNG chunks in their original pre/post-IDAT region, including
// opaque compressed metadata. Legacy metadata-free GSC1 remains unchanged.
namespace mica::gsc::pngmeta {
constexpr size_t limit = 512u << 20;
constexpr size_t overhead = 16; // GSM1 + two u32 lengths + CRC
inline U big(const Byte* p) { return U(p[0])<<24 | U(p[1])<<16 | U(p[2])<<8 | p[3]; }
inline U little(const Byte* p) { return U(p[3])<<24 | U(p[2])<<16 | U(p[1])<<8 | p[0]; }
inline void putLittle(Bytes& b, U v) {
    for (unsigned i=0; i<4; ++i) b.push_back(Byte(v >> (8*i)));
}
constexpr std::array<U,256> makeTable() {
    std::array<U,256> t{};
    for (U i=0;i<256;++i) {
        U c=i;
        for (int k=0;k<8;++k) c = (c>>1) ^ ((c&1) ? 0xedb88320u : 0u);
        t[i]=c;
    }
    return t;
}
inline U crc(const Byte* p, size_t n) {
    static constexpr auto table=makeTable();
    U c=~0u;
    while(n--) c=table[(c^*p++)&255]^(c>>8);
    return ~c;
}
inline bool tag(const Byte* p, const char* name) { return std::memcmp(p,name,4)==0; }
inline bool oneOf(std::string_view key, std::initializer_list<std::string_view> keys) {
    for (auto k:keys) if (key==k) return true;
    return false;
}
inline bool validType(const Byte* p) {
    for (int i=0;i<4;++i) {
        unsigned c=p[i]&~32u;
        if (c<'A' || c>'Z') return false;
    }
    return !(p[2]&32);
}
inline size_t chunkSize(const Byte* p, size_t remain) {
    check(remain>=12 && validType(p+4), "Invalid PNG metadata chunk");
    size_t n=big(p);
    check(n<=remain-12, "Invalid PNG metadata chunk length");
    return n+12;
}
struct ChunkState {
    bool palette=false;
    unsigned colors=0;
    unsigned seen=0,count=0;
    void accept(const Byte* p, size_t bytes, bool post, unsigned channels) {
        check(count++ < (1u<<20),"Too many PNG metadata chunks");
        auto type=p+4;
        std::string_view key(reinterpret_cast<const char*>(type),4);
        auto n=bytes-12;
        auto d=p+8;
        check(crc(type,n+4)==big(d+n),"PNG metadata CRC mismatch");
        constexpr std::array<std::string_view,15> single={
            "PLTE","cHRM","cICP","gAMA","iCCP","mDCV","cLLI","sBIT",
            "sRGB","bKGD","hIST","eXIf","pHYs","tIME","sTER"
        };
        for(unsigned i=0;i<single.size();++i) if (key==single[i]) {
            check(!(seen&(1u<<i)),"Duplicate PNG metadata chunk");
            seen|=1u<<i;
        }
        const bool color=oneOf(key,{"cHRM","cICP","gAMA","iCCP","mDCV","cLLI","sBIT","sRGB"});
        const bool before=color || oneOf(key,{"PLTE","bKGD","hIST","eXIf","pHYs","sPLT","sTER"});
        check(!(post&&before) && !(palette&&color), "Invalid PNG metadata chunk order");
        if (key=="PLTE") {
            check(!palette && !(seen&((1u<<9)|(1u<<10))) && n && n<=768 && n%3==0,
                  "Invalid suggested PNG palette order or length");
            palette=true; colors=unsigned(n/3);
        } else {
            check((type[0]&32) && !oneOf(key,{"acTL","fcTL","fdAT","tRNS"}), "Invalid GSC PNG metadata type");
            check(before || key=="tIME" || (type[3]&32), "Unsafe unknown PNG metadata; use GSA for complete originals");
        }
        if(key=="cHRM") check(n==32,"Invalid PNG cHRM");
        if(key=="cICP") check(n==4,"Invalid PNG cICP");
        if(key=="gAMA") check(n==4 && big(d),"Invalid PNG gAMA");
        if(key=="mDCV") check(n==24,"Invalid PNG mDCV");
        if(key=="cLLI") check(n==8,"Invalid PNG cLLI");
        if(key=="sRGB") check(n==1 && d[0]<=3,"Invalid PNG sRGB");
        if(key=="pHYs") check(n==9 && d[8]<=1,"Invalid PNG pHYs");
        if(key=="tIME") check(n==7,"Invalid PNG tIME");
        if(key=="sBIT") {
            check(n==channels,"PNG sBIT does not match RGB(A) output; use GSA");
            for(size_t i=0;i<n;++i) check(d[i]&&d[i]<=8,"Invalid PNG sBIT");
        }
        if(key=="bKGD") {
            check(n==6,"PNG bKGD does not match RGB(A) output; use GSA");
            for(size_t i=0;i<n;i+=2) check(!d[i],"Invalid PNG bKGD");
        }
        if(key=="hIST") check(palette&&n==2*colors,"PNG hIST lacks a compatible palette; use GSA");
    }
};
struct Section { const Byte* data=nullptr; size_t size=0; };
struct Trailer { Section pre,post; };
struct Chunks { Bytes pre,post; };

inline void validate(Section s, bool post, unsigned channels, ChunkState& state) {
    size_t i=0;
    while(i<s.size) {
        const auto n=chunkSize(s.data+i,s.size-i);
        state.accept(s.data+i,n,post,channels); i+=n;
    }
}
inline Trailer read(const Byte* frame, size_t bytes, size_t rasterBytes, unsigned channels) {
    check(frame && rasterBytes>=4 && rasterBytes<=bytes && bytes<=limit,"Invalid GSC metadata length");
    const size_t rest=bytes-rasterBytes;
    if(!rest) return {};
    const auto p=frame+rasterBytes;
    check((channels==3||channels==4) && rest>=overhead && tag(p,"GSM1"),"Unknown GSC metadata suffix");
    const size_t pre=little(p+4), post=little(p+8);
    check(pre<=rest-overhead && post==rest-overhead-pre && pre+post,"Invalid GSC metadata sizes");
    check(crc(p-4,rest)==little(frame+bytes-4),"GSC metadata checksum mismatch");
    Trailer t{{p+12,pre},{p+12+pre,post}};
    ChunkState state;
    validate(t.pre,false,channels,state); validate(t.post,true,channels,state);
    return t;
}
inline void append(Bytes& frame, const Chunks& metadata) {
    if(metadata.pre.empty() && metadata.post.empty()) return;
    check(frame.size()>=4 && Wide(frame.size())+overhead+metadata.pre.size()+metadata.post.size()<=limit,
          "GSC image with metadata exceeds 512 MiB");
    const size_t start=frame.size();
    frame.reserve(start+overhead+metadata.pre.size()+metadata.post.size());
    frame.insert(frame.end(),{'G','S','M','1'});
    putLittle(frame,U(metadata.pre.size())); putLittle(frame,U(metadata.post.size()));
    frame.insert(frame.end(),metadata.pre.begin(),metadata.pre.end());
    frame.insert(frame.end(),metadata.post.begin(),metadata.post.end());
    putLittle(frame,crc(frame.data()+start-4,frame.size()-start+4));
}

// Existing PNG validation verifies structure and all chunk CRCs on the GPU.
// This scan only copies independently exportable metadata. For color-layout
// dependent chunks a lossless PNG rewrite is not always possible: fail closed
// and tell the caller to use GSA rather than lose or mislabel that metadata.
inline Chunks collect(const Bytes& png, U originalType, U channels) {
    check(png.size()>=57 && png.size()<=limit &&
          std::memcmp(png.data(),"\211PNG\r\n\032\n",8)==0,"Invalid PNG metadata source");
    Chunks result;
    ChunkState state;
    bool post=false,ended=false;
    size_t i=8;
    while(i<png.size()) {
        auto p=png.data()+i;
        const size_t n=chunkSize(p,png.size()-i);
        auto t=p+4;
        if(tag(t,"IDAT")) post=true;
        else if(tag(t,"IEND")) { ended=true; i+=n; break; }
        else if(!tag(t,"IHDR") && !tag(t,"tRNS") && !(tag(t,"PLTE") && originalType==3)) {
            if(tag(t,"iCCP"))
                check(originalType!=0 && originalType!=4, "Grayscale ICC cannot be copied into RGB(A); use GSA");
            state.accept(p,n,post,channels);
            auto& section=post?result.post:result.pre;
            section.insert(section.end(),p,p+n);
        }
        i+=n;
    }
    check(post && ended && i==png.size(),"Invalid PNG metadata source end");
    return result;
}

// The generated PNG has only IHDR, a single IDAT, and IEND. Insert the
// validated exact chunks at those boundaries; no image re-encoding on CPU.
inline void restore(Bytes& png, const Trailer& t) {
    if(!t.pre.size && !t.post.size) return;
    check(png.size()>=57 && tag(png.data()+12,"IHDR") &&
          tag(png.data()+37,"IDAT") && tag(png.data()+png.size()-8,"IEND") &&
          Wide(big(png.data()+33))+57==png.size(),"Invalid generated PNG layout");
    check(Wide(png.size())+t.pre.size+t.post.size<=limit,"GSC PNG export with metadata exceeds 512 MiB");
    // Resize once and move in reverse order; avoid a second full image allocation.
    const auto end=png.size()-12;
    png.resize(png.size()+t.pre.size+t.post.size);
    std::memmove(png.data()+end+t.pre.size+t.post.size,png.data()+end,12);
    std::memmove(png.data()+33+t.pre.size,png.data()+33,end-33);
    if(t.pre.size) std::memcpy(png.data()+33,t.pre.data,t.pre.size);
    if(t.post.size) std::memcpy(png.data()+end+t.pre.size,t.post.data,t.post.size);
}
}
