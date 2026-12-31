// DIC1 shares the image-specific FIT1 regression and the TUR1 fast paths.
#include "common/regression.hpp"

using namespace shcodec;
namespace {
struct Entry {
    uint8_t last=0,hits=0;
    inline void update(int v){
        hits=uint8_t(last!=v ? 1:std::min(255,int(hits)+1));
        last=uint8_t(v);
    }
};

template<int C,class IO>
void dictPlane(IO& io,const Fits& table,int w,int h,const uint8_t* src,uint8_t* dst) {
    Window img(w);
    SpatialErrors errors(w);
    auto model=std::make_unique<DictionaryModel>();
    auto& [m,prob]=*model;
#ifndef SH_NO_CACHE
    const int d=img.d;
    auto* g=img.rgb.data();
    auto* r=g+img.area;
    std::vector<Entry> cache(C==1?256:65536);
#endif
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
        // Per-strip color dictionary. Index green by its left/top pair;
        // index red by green, and blue by the exact (green, red) pair.
        // No index bits: the decoder already knows the key and table.
#ifndef SH_NO_CACHE
        const int key=C==0?g[k-1]*256+g[k-d]:C==1?g[k]:g[k]*256+g[k]+r[k];
        Entry& entry=cache[key];
        const int v=entry.last;
        const int confidence=(entry.hits>0)+(entry.hits>1)+(entry.hits>4);

        // Repeated recent matches sharpen the zero-error probability.
        const int ctx=border+3*int(v==p)*confidence;
#else
        const int ctx=border;
#endif
        const int low=std::min(26,level);
        int magnitude=std::abs(value-p),mag=0;
        if(io.bit(prob[category][ctx][low],magnitude!=0))
            mag=1+m.mag[category][border][level].code(io,magnitude-1);
        int sign=0;
        if(mag>std::min(p,255-p))sign=p>=128;
        else if(mag){
            const int direction=a.eg?1+(a.eg>0):a.base!=p?3+(a.base>p):0;
            auto& signModel=m.sign[direction][level/4][(((delta+512)&1023)*6)>>10][std::min(mag-1,2)];
            sign=io.bit(signModel,value<p);
        }
        int result=p+(sign?-mag:mag);
        if(unsigned(result)>255u)throw 1;
        if constexpr(!IO::writing) dst[pos]=uint8_t(result);
        img.rgb[k+C*img.area]=int16_t(result-(C?img.rgb[k]:0));
        errors.current[x+1]=int16_t(result-p);
#ifndef SH_NO_CACHE
        entry.update(result);
#endif
    }
}
template<class IO>
void dictBand(IO& io,const Fits& table,int w,int h,int i,int count,const uint8_t* src,uint8_t* dst) {
    const int y=i*h/count;
    const int rows=(i+1)*h/count-y;
    if constexpr(IO::writing)src+=3*w*y;else dst+=3*w*y;
    dictPlane<0>(io,table,w,rows,src,dst);
    dictPlane<1>(io,table,w,rows,src,dst);
    dictPlane<2>(io,table,w,rows,src,dst);
}
}

extern "C" int dic_encode(int mode,int threads,int w,int h,const uint8_t* rgb,uint8_t** out,size_t* size) {
    if(!out || !size) return 1;
    *out=nullptr;*size=0;
    if(!rgb || !valid(w,h) || mode || threads<1 || threads>8)return 1;
    try {
        const size_t n=size_t(w)*h;
        Palette palette;
        if(n<65536 || choose(rgb,n) || palette.collect(rgb,n)) {
            return turboFallback("DIC1",mode,threads,w,h,rgb,out,size);
        }
        const int count=std::min({8,h,int(n/74000+1)});
        Fits table{};
        if(!train(table,w,h,count,threads,rgb))return 2;
        return encodeBands<dictBand<Encoder>>("DIC1",mode,threads,w,h,rgb,table,count,out,size);
    }catch(...){return 2;}
}
int shcodec::dictionaryPayload(int threads,const uint8_t* src,size_t size,int w,int h,uint8_t* rgb) {
    return decodeBands<dictBand<Decoder>>(threads,src,size,w,h,rgb);
}
extern "C" int dic_decode(int threads,const uint8_t* src,size_t size,int w,int h,uint8_t* rgb) {
    if(!validHeader("DIC1",threads,src,size,w,h,rgb))return 1;
    return shcodec::dictionaryPayload(threads,src,size,w,h,rgb);
}
extern "C" void dic_free(uint8_t* p){std::free(p);}
