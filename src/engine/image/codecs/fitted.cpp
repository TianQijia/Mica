// FIT1. Fit fixed, image-specific context predictors at the encoder.
// Keep all saved coefficients in the stream and use only integers at decode.
#include "common/regression.hpp"

using namespace shcodec;
namespace {
template<int C,class IO>
void fittedPlane(IO& io,const Fits& table,int w,int h,const uint8_t* src,uint8_t* dst) {
    Window img(w);
    SpatialErrors errors(w);
    auto model=std::make_unique<FastModel>();
    auto& m=*model;

    for(int y=0;y<h;++y,errors.next())for(int x=0,first=img.line<C>(y,h,IO::writing?src:dst);x<w;x++) {
        const int k=first+x,pos=3*(y*w+x)+rgbOrder[C];
        Features a;
        a.get<C>(img,k);
        const int delta=table[C][a.bucketID].predict(a.f);
        const int p=std::clamp(a.base+((delta+512)>>10),0,255);
        const int energy=errors.energy(x,a.rough,a.base-p);
        const int level=bucket(energy),cross=std::abs(a.eg);
        const int category=(cross>0)+(cross>3)+(cross>12);
        const int border=(p==0||p==255)?1:a.flat?2:0;
        int value=0;
        if constexpr(IO::writing)value=src[pos];
        int mgn=m.mag[category][border][level].code(io,std::abs(value-p)),res=0;
        if(mgn>std::min(p,255-p))res=p<128?mgn:-mgn;
        else if(mgn) {
            const int direction=a.eg?1+(a.eg>0):a.base!=p?3+(a.base>p):0;
            auto& sign=m.sign[direction][level/4][(((delta+512)&1023)*6)>>10][std::min(mgn-1,2)];
            res=io.bit(sign,value<p)?-mgn:mgn;
        }
        int result=p+res;
        if constexpr(!IO::writing) {
            if(unsigned(result)>255) throw 1;
            dst[pos]=uint8_t(result);
        }
        img.rgb[k+C*img.area]=int16_t(result-(C?img.rgb[k]:0));
        errors.current[x+1]=int16_t(res);
    }
}
template<class IO>
void fittedBand(IO& io,const Fits& table,int w,int h,int i,int count,const uint8_t* src,uint8_t* dst) {
    const int y=i*h/count;
    const int rows=(i+1)*h/count-y;
    if constexpr(IO::writing)src+=3*w*y;else dst+=3*w*y;
    fittedPlane<0>(io,table,w,rows,src,dst);
    fittedPlane<1>(io,table,w,rows,src,dst);
    fittedPlane<2>(io,table,w,rows,src,dst);
}
}

extern "C" int fit_encode(int mode,int threads,int w,int h,const uint8_t* rgb,uint8_t** out,size_t* size) {
    if(!out || !size) return 1;
    *out=nullptr;*size=0;
    if(!rgb || !valid(w,h) || mode || threads<1 || threads>8)return 1;
    try {
        const size_t n=size_t(w)*h;
        Palette palette;
        if(n<65536 || choose(rgb,n) || palette.collect(rgb,n)) {
            return turboFallback("FIT1",mode,threads,w,h,rgb,out,size);
        }
        const int count=std::min({8,h,int(n/74000+1)});
        Fits table{};
        if(!train(table,w,h,count,threads,rgb))return 2;
        return encodeBands<fittedBand<Encoder>>("FIT1",mode,threads,w,h,rgb,table,count,out,size);
    }catch(...){return 2;}
}

int shcodec::fittedPayload(int threads,const uint8_t* src,size_t size,int w,int h,uint8_t* rgb) {
    return decodeBands<fittedBand<Decoder>>(threads,src,size,w,h,rgb);
}
extern "C" int fit_decode(int threads,const uint8_t* src,size_t size,int w,int h,uint8_t* rgb) {
    if(!validHeader("FIT1",threads,src,size,w,h,rgb))return 1;
    return decodeBands<fittedBand<Decoder>>(threads,src,size,w,h,rgb);
}
extern "C" void fit_free(uint8_t* p){std::free(p);}
