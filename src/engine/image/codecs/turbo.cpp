// TUR1. Reuse DEN1's sparse ink model and ADA2's integer range coding primitives.
#include "common/turbo_bands.hpp"
#include "payload.hpp"

using namespace shcodec;
extern "C" int tur_encode(int mode,int threads,int w,int h,const uint8_t* rgb,uint8_t** out,size_t* size) {
    if(!out || !size) return 1;
    *out=nullptr; *size=0;
    if(!rgb || !valid(w,h) || mode!=0 || threads<1 || threads>8) return 1;
    try {
        const size_t n=size_t(w)*h;
        Palette palette;
        const int method=palette.collect(rgb,n)?2:choose(rgb,n);
        // Avoid extra warm-up tables for tiny images. The band count is
        // recorded so a decoder can use a different number of workers.
        const int budget=method==2?4:method==1?12:16;
        const int bands=std::min({h,budget,int(1+n/80000)});
        std::vector<Encoder> result(bands);
        if(!parallel(threads,bands,[&](int i) {
            auto& io=result[i];
            io.bytes.reserve(n/bands*5/4+32);
            band(io,palette,method,w,h,i,bands,rgb,nullptr);
            io.finish();
        })) return 2;
        const size_t overhead=turHeader+bands*4+3*palette.count;
        size_t len=overhead;
        for(auto& io:result) len+=io.bytes.size();
        auto* data=static_cast<uint8_t*>(std::malloc(len));
        if(!data) return 2;
        std::memcpy(data,"TUR1",4);
        put32(data+4,unsigned(mode));
        put32(data+8,unsigned(w));
        put32(data+12,unsigned(h));
        data[16]=uint8_t(method); data[17]=uint8_t(bands);
        data[18]=uint8_t(palette.count); data[19]=uint8_t(palette.count>>8);
        for(int i=0;i<palette.count;++i)
            for(int j=0;j<3;++j) data[turHeader+4*bands+3*i+j]=uint8_t(palette.rgb[i]>>(8*j));
        size_t offset=overhead;
        for(int i=0;i<bands;++i) {
            const auto& b=result[i].bytes;
            put32(data+turHeader+4*i,uint32_t(b.size()));
            std::memcpy(data+offset,b.data(),b.size());
            offset+=b.size();
        }
        *out=data;*size=len;
        return 0;
    } catch(...) { return 2; }
}

int shcodec::turboFallback(const char* tag,int mode,int threads,int w,int h,
                           const uint8_t* rgb,uint8_t** out,size_t* size){
    int rc=tur_encode(mode,threads,w,h,rgb,out,size);
    if(rc==0)std::memcpy(*out,tag,4);
    return rc;
}

// The caller validated the common 16-byte prefix, which may belong to
// another codec. Offsets below are relative to the original stream.
int shcodec::turboPayload(int threads,const uint8_t* src,size_t size,int w,int h,uint8_t* rgb) {
    if(size<turHeader || src[16]>2) return 1;
    const int bands=src[17];
    if(bands<1 || bands>maxBands || bands>h || size<turHeader+4*bands) return 1;
    std::array<size_t,maxBands+1> offsets{};
    Palette palette;
    palette.count=int(src[18])+256*src[19];
    offsets[0]=turHeader+4*bands+3*palette.count;
    if(offsets[0]>size || palette.count>256 || (palette.count>0)!=(src[16]==2)) return 1;
    for(int i=0;i<palette.count;++i)
        palette.rgb[i]=Palette::get(src+turHeader+4*bands+3*i);
    for(int i=0;i<bands;++i) {
        const size_t bytes=get32(src+turHeader+i*4);
        if(bytes<5 || bytes>size-offsets[i] || src[offsets[i]]!=0) return 1;
        offsets[i+1]=offsets[i]+bytes;
    }
    if(offsets[bands]!=size) return 1;
    return parallel(threads,bands,[&](int i) {
        Decoder io(src+offsets[i],offsets[i+1]-offsets[i]);
        band(io,palette,src[16],w,h,i,bands,nullptr,rgb);
        if(io.p!=io.end || io.value!=0) throw 1;
    }) ? 0 : 3;
}

extern "C" int tur_decode(int threads,const uint8_t* src,size_t size,int w,int h,uint8_t* rgb) {
    if(!validHeader("TUR1",threads,src,size,w,h,rgb))return 1;
    return turboPayload(threads,src,size,w,h,rgb);
}
extern "C" void tur_free(uint8_t* p){std::free(p);}
