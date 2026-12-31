// DEN1. Reuse ADA2's fixed arithmetic primitives and dense-image predictor.
#include "common/ink.hpp"
#include <cstddef>
#include <memory>

using namespace shcodec;
namespace {
constexpr size_t dense_header=header+1;

// Shrink sparse leaf estimates towards coarse pooled frequency estimates.
// The model sees the same decoded bit stream in both directions.
template<class IO>
struct Pool {
    static constexpr bool writing=IO::writing;
    IO& io;
    static_assert(sizeof(Distribution)==72*sizeof(Frequency));
    Frequency groups[3][32][72];
    Frequency signs[3][11][8][4];
    uintptr_t origin=0;
    explicit Pool(IO& stream):io(stream){}
    inline unsigned bit(Frequency& leaf,unsigned v) {
        // The first symbol always starts with black padding, flat context 1,
        // first prefix. Compute field indices relative to that array element.
        if(!origin) origin=uintptr_t(&leaf)-offsetof(Channel,probs)-32*sizeof(Distribution);
        const auto ix=uintptr_t(&leaf)-origin;
        const int plane=int(ix/sizeof(Channel));
        const auto off=ix%sizeof(Channel);
        Frequency* second;
        if(off>=offsetof(Channel,sign)) {
            const unsigned k=(off- offsetof(Channel,sign))/sizeof(Frequency);
            second=&signs[plane][k/32%11][k/4%8][k%4];
        } else {
            const unsigned k=(off- offsetof(Channel,probs))/sizeof(Frequency);
            second=&groups[plane][k/72%32][k%72];
        }
        constexpr int weight=12;
        const int bonus=(weight*second->zero+second->total/2)/second->total;
        Frequency mix{uint16_t(leaf.zero+bonus),uint16_t(leaf.total+weight)};
        if(mix.total>=1024) mix=leaf;
        const unsigned out=io.bit(mix,v);
        leaf.observe(out);
        second->observe(out);
        return out;
    }
};
template<class IO>
void process(IO& io,bool sparse,int w,int h,const uint8_t* src,uint8_t* dst) {
    if(sparse) ink(io,w,h,src,dst);
    else {auto pool=std::make_unique<Pool<IO>>(io); run(*pool,w,h,src,dst);}
}
} // namespace

extern "C" int den_encode(int mode,int,int w,int h,const uint8_t* rgb,uint8_t** out,size_t* size) {
    if(!out || !size) return 1;
    *out=nullptr; *size=0;
    if(!rgb || !valid(w,h) || mode) return 1;
    try {
        size_t white=0;
        const size_t count=size_t(w)*h;
        for(size_t i=0;i<count;i+=17) white+=((rgb[i*3]&rgb[i*3+1]&rgb[i*3+2])==255);
        Encoder io;
        io.bytes.reserve(count+dense_header);
        io.bytes.resize(dense_header);
        std::memcpy(io.bytes.data(),"DEN1",4);
        put32(io.bytes.data()+4,unsigned(mode));
        put32(io.bytes.data()+8,unsigned(w));
        put32(io.bytes.data()+12,unsigned(h));
        io.bytes[16]=uint8_t(white*34>count);
        process(io,io.bytes[16],w,h,rgb,nullptr);
        io.finish();
        *out=static_cast<uint8_t*>(std::malloc(io.bytes.size()));
        if(!*out) return 2;
        std::memcpy(*out,io.bytes.data(),io.bytes.size());
        *size=io.bytes.size();
        return 0;
    }catch(...){return 2;}
}
extern "C" int den_decode(int,const uint8_t* src,size_t size,int w,int h,uint8_t* rgb) {
    if(!src || !rgb || !valid(w,h) || size<dense_header+5 || std::memcmp(src,"DEN1",4) ||
       get32(src+4)!=0 || get32(src+8)!=unsigned(w) || get32(src+12)!=unsigned(h) || src[16]>1 || src[dense_header]) return 1;
    try {
        Decoder io(src+dense_header,size-dense_header);
        process(io,src[16]!=0,w,h,nullptr,rgb);
        return io.p==io.end && io.value==0 ? 0 : 3;
    }catch(...){return 3;}
}
extern "C" void den_free(uint8_t* p) {std::free(p);}
