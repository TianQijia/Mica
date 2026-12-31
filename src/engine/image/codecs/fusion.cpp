// FUS1 reuses LAT1's exact correction and replaces the general-purpose
// fallback with an online color dictionary. Neither stage sees the source file.
#include "common/jpeg_correction.hpp"

extern "C" int dic_encode(int,int,int,int,const uint8_t*,uint8_t**,size_t*);
extern "C" void dic_free(uint8_t*);

extern "C" int fus_encode(int mode,int threads,int w,int h,const uint8_t* rgb,uint8_t** out,size_t* n){
    return shcodec::correction::encode<dic_encode,dic_free>("FUS1",mode,threads,w,h,rgb,out,n);
}
extern "C" int fus_decode(int threads,const uint8_t* data,size_t n,int w,int h,uint8_t* rgb){
    return shcodec::correction::decode<shcodec::dictionaryPayload>("FUS1",threads,data,n,w,h,rgb);
}
extern "C" void fus_free(uint8_t* p){dic_free(p);}
