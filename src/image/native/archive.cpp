// An encoder-only policy. Compare two complete payloads, preserving the winning
// format's signature so a reader needs neither the search nor an extra container.
#include <cstdlib>
#include <cstdint>
#include <cstring>
#define ARC_API(name) extern "C" int name##_encode(int,int,int,int,const uint8_t*,uint8_t**,size_t*); \
   extern "C" int name##_decode(int,const uint8_t*,size_t,int,int,uint8_t*); \
   extern "C" void name##_free(uint8_t*);
ARC_API(qc) ARC_API(fus)
extern "C" int arc_encode(int mode,int t,int w,int h,const uint8_t* src,uint8_t** out,size_t* bytes){
    if(!out||!bytes||!src||mode)return 1;
    *out=nullptr;*bytes=0;
    uint8_t *a=nullptr,*b=nullptr;size_t m=0,n=0;
    // Even a specialized FUS1 palette or sketch can lose to QCH1 Fine.
    // Keep the other encoder's output if one reaches a resource limit.
    const bool fusion=!fus_encode(0,t,w,h,src,&a,&m)&&a&&m;
    const bool fine=!qc_encode(1,t,w,h,src,&b,&n)&&b&&n;
    if(!fusion&&!fine){fus_free(a);qc_free(b);return 2;}
    if(fine&&(!fusion||n<m)){fus_free(a); *out=b;*bytes=n;}
    else{qc_free(b); *out=a;*bytes=m;}
    return 0;
}
extern "C" int arc_decode(int t,const uint8_t* data,size_t n,int w,int h,uint8_t* out){
    if(!data||n<4)return 1;
    if(!std::memcmp(data,"FUS1",4))return fus_decode(t,data,n,w,h,out);
    if(!std::memcmp(data,"QCH1",4))return qc_decode(t,data,n,w,h,out);
    return 1;
}
extern "C" void arc_free(uint8_t* p){std::free(p);}
