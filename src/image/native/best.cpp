// PRO1. A reversible change of scan direction and component order costs only
// an id in the header. Compare complete streams and decode just the winner.
#include <algorithm>
#include <cstdint>
#include "../../image_limits.hpp"
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>
extern "C" int fit_encode(int,int,int,int,const uint8_t*,uint8_t**,size_t*);
extern "C" int fit_decode(int,const uint8_t*,size_t,int,int,uint8_t*);
extern "C" void fit_free(uint8_t*);
namespace {
using Bytes=std::vector<uint8_t>;
void put(uint8_t *p,unsigned v){for(int j=0;j<4;j++)p[j]=uint8_t(v>>(8*j));}
bool allowed(int w,int h){return w>0&&h>0&&shlimit::dimensions(w,h);}
void rearrange(int variant,int w,int h,const uint8_t* src,uint8_t* out) {
    // Variants 1, 2 and 3 are involutions. Use cache tiles when transposing.
    const int a=variant==1?1:0, b=variant==1?0:variant==3?2:1,c=variant==3?1:2;
    for(int j=0;j<h;j+=32)for(int i=0;i<w;i+=32)
        for(int y=j;y<std::min(h,j+32);y++)for(int x=i;x<std::min(w,i+32);x++){
            const auto *p=src+3*(w*y+x);
            auto *q=out+3*(variant==2?x*h+y:w*y+x);
            q[0]=p[a]; q[1]=p[b]; q[2]=p[c];
        }
}
}
extern "C" int pro_encode(int mode,int threads,int w,int h,const uint8_t* rgb,uint8_t** out,size_t* size) {
    if(!out||!size)return 1;
    *out=nullptr; *size=0;
    if(!rgb||!allowed(w,h)||mode||threads<1||threads>8)return 1;
    try {
        std::unique_ptr<uint8_t,decltype(&fit_free)> best(nullptr,fit_free);
        int selected=0;
        size_t count=0;
        Bytes tmp;
        const int candidates=size_t(w)*h<1000000?4:3;
        for(int i=0;i<candidates;i++) {
            if(i){tmp.resize(size_t(w)*h*3);rearrange(i,w,h,rgb,tmp.data());}
            uint8_t *raw=nullptr; size_t n=0;
            if(fit_encode(0,threads,i==2?h:w,i==2?w:h,i?tmp.data():rgb,&raw,&n))return 2;
            std::unique_ptr<uint8_t,decltype(&fit_free)> current(raw,fit_free);
            if(!raw||n<20)return 2;
            const bool simple=raw[16]!=3;
            if(!best||n<count){best=std::move(current);selected=i;count=n;}
            if(simple)break;  // Small pictures, ink and palette already have dedicated paths.
        }
        auto *p=best.get();
        std::memcpy(p,"PRO1",4);put(p+4,selected);put(p+8,w);put(p+12,h);
        *out=best.release();*size=count;return 0;
    }catch(...){return 2;}
}
extern "C" int pro_decode(int threads,const uint8_t* src,size_t n,int w,int h,uint8_t* rgb){
    if(!src||!allowed(w,h)||!rgb||n<20||threads<1||threads>8||std::memcmp(src,"PRO1",4)||
       src[4]>3||src[5]||src[6]||src[7])return 1;
    try {
        uint8_t sz[8];put(sz,w);put(sz+4,h);
        if(std::memcmp(sz,src+8,8))return 1;
        int v=src[4],a=v==2?h:w,b=v==2?w:h;
        Bytes coded(src,src+n),tmp(v?size_t(w)*h*3:0);
        auto* p=coded.data();
        std::memcpy(p,"FIT1",4);put(p+4,0);put(p+8,a);put(p+12,b);
        if(fit_decode(threads,p,n,a,b,v?tmp.data():rgb))return 2;
        if(v)rearrange(v,a,b,tmp.data(),rgb);
        return 0;
    }catch(...){return 2;}
}
extern "C" void pro_free(uint8_t* p){fit_free(p);}
