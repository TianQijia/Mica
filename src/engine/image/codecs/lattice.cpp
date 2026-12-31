// LAT1: reversible proxy plus an exact correction stream. Only the uncompressed
// RGB buffer is visible to the detector and to the encoder. No file metadata.
#include "common/jpeg_correction.hpp"

extern "C" int fit_encode(int,int,int,int,const uint8_t*,uint8_t**,size_t*);
extern "C" void fit_free(uint8_t*);

extern "C" int lat_encode(int mode,int threads,int w,int h,const uint8_t* rgb,uint8_t** out,size_t* n){
    return shcodec::correction::encode<fit_encode,fit_free>("LAT1",mode,threads,w,h,rgb,out,n);
}
extern "C" int lat_decode(int threads,const uint8_t* data,size_t n,int w,int h,uint8_t* rgb){
    return shcodec::correction::decode<shcodec::fittedPayload>("LAT1",threads,data,n,w,h,rgb);
}
extern "C" void lat_free(uint8_t* p){fit_free(p);}
