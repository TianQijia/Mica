// Adaptive predictive RGB codec. No pretrained parameters or external libraries.
#include "common/adaptive_predictor.hpp"

using namespace shcodec;
extern "C" int ada_encode(int mode,int threads,int w,int h,const uint8_t* rgb,uint8_t** out,size_t* size) {
    (void)threads;
    if(!out || !size) return 1;
    *out=nullptr; *size=0;
    if(!rgb || !valid(w,h) || mode!=0) return 1;
    try {
        Encoder io;
        io.bytes.reserve(size_t(w)*h*5/4+header);
        io.bytes.resize(header);
        std::memcpy(io.bytes.data(),"ADA2",4);
        put32(io.bytes.data()+4,unsigned(mode));
        put32(io.bytes.data()+8,unsigned(w));
        put32(io.bytes.data()+12,unsigned(h));
        run(io,w,h,rgb,nullptr);
        io.finish();
        auto *result=static_cast<uint8_t*>(std::malloc(io.bytes.size()));
        if(!result) return 2;
        std::memcpy(result,io.bytes.data(),io.bytes.size());
        *out=result; *size=io.bytes.size();
        return 0;
    } catch (...) {return 2;}
}
extern "C" int ada_decode(int threads,const uint8_t* src,size_t size,int w,int h,uint8_t* rgb) {
    (void)threads;
    if(!src || !rgb || !valid(w,h) || size<header+5 || std::memcmp(src,"ADA2",4) ||
       get32(src+4)!=0 || get32(src+8)!=unsigned(w) || get32(src+12)!=unsigned(h) || src[header]!=0) return 1;
    try {
        Decoder io(src+header,size-header);
        run(io,w,h,nullptr,rgb);
        return io.p==io.end && io.value==0 ? 0 : 3;
    } catch (...) {return 3;}
}
extern "C" void ada_free(uint8_t* p) {std::free(p);}
