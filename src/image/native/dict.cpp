// DIC1 shares the image-specific FIT1 regression and the TUR1 fast paths.
#define fit_ada_encode dic_ada_encode
#define fit_ada_decode dic_ada_decode
#define fit_ada_free dic_ada_free
#define fit_den_encode dic_den_encode
#define fit_den_decode dic_den_decode
#define fit_den_free dic_den_free
#define fit_tur_encode dic_tur_encode
#define fit_tur_decode dic_tur_decode
#define fit_tur_free dic_tur_free
#define fit_encode dic_fit_encode
#define fit_decode dic_fit_decode
#define fit_free dic_fit_free
#include "fitted.cpp"
#undef fit_encode
#undef fit_decode
#undef fit_free
#undef fit_ada_encode
#undef fit_ada_decode
#undef fit_ada_free
#undef fit_den_encode
#undef fit_den_decode
#undef fit_den_free
#undef fit_tur_encode
#undef fit_tur_decode
#undef fit_tur_free

namespace {
struct Entry {
    uint8_t last=0,hits=0;
    inline void update(int v){
        hits=uint8_t(last!=v ? 1:std::min(255,int(hits)+1));
        last=uint8_t(v);
    }
};

struct PlaneState {
    FastModel m{};
    Frequency prob[4][12][27];
};

template<int C,class IO>
void dictPlane(IO& io,const Fits& table,Samples& img,const uint8_t* src,uint8_t* dst,int16_t* errors) {
    auto state=std::make_unique<PlaneState>();
    auto& m=state->m;
    auto& prob=state->prob;
    const int d=img.d;
    auto* g=img.rgb.data();
    auto* r=g+img.area;
#ifndef SH_NO_CACHE
    std::vector<Entry> cache(C==1?256:65536);
#endif
    for(int y=0;y<img.h;y++)for(int x=0;x<img.w;x++) {
        const int k=img.first(y)+x,pos=3*(y*img.w+x)+rgbOrder[C];

        Features a;
        a.get<C>(img,k);
        const int delta=table[C][a.bucketID].predict(a.f);
        const int p=std::clamp(a.base+((delta+512)>>10),0,255);
        const auto* e=errors+k;
        const int energy=a.rough+4*(std::abs(e[-1])+std::abs(e[-d])+std::abs(a.base-p))+
                         2*(std::abs(e[-d-1])+std::abs(e[-d+1]));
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
        errors[k]=int16_t(result-p);
#ifndef SH_NO_CACHE
        entry.update(result);
#endif
    }
}
template<class IO>
void dictBand(IO& io,const Fits& table,int w,int h,int i,int count,const uint8_t* src,uint8_t* dst) {
    const int y=i*h/count;
    Samples img(w,(i+1)*h/count-y);
    if constexpr(IO::writing)src+=3*w*y;else dst+=3*w*y;
    std::vector<int16_t> errors(img.area);
    dictPlane<0>(io,table,img,src,dst,errors.data());
    dictPlane<1>(io,table,img,src,dst,errors.data());
    dictPlane<2>(io,table,img,src,dst,errors.data());
}
int dic_decode_payload(int threads,const uint8_t* src,size_t size,int w,int h,uint8_t* rgb) {
    if(!src || !rgb || !valid(w,h) || threads<1 || threads>8 || size<turHeader)return 1;
    try {
        if(src[16]<3)
            return tur_decode_payload(threads,src,size,w,h,rgb);
        const int count=src[17];
        const size_t begin=turHeader+coeffBytes;
        if(src[16]!=3 || src[18] || src[19] || count<1 || count>16 || count>h || size<begin+count*4)return 1;
        Fits table{};
        auto* p=src+turHeader;
        for(auto& plane:table)for(auto& row:plane)for(auto& v:row.coef) {
            v=int16_t(p[0]+256*p[1]);p+=2;
            if(v< -3072 || v>3072)return 1;
        }
        size_t offset[17]={begin+count*4};
        for(int j=0;j<count;++j){
            const size_t bytes=get32(p+4*j);
            if(bytes<5 || bytes>size-offset[j] || src[offset[j]])return 1;
            offset[j+1]=offset[j]+bytes;
        }
        if(offset[count]!=size)return 1;
        return parallel(threads,count,[&](int j) {
            Decoder io(src+offset[j],offset[j+1]-offset[j]);
            dictBand(io,table,w,h,j,count,nullptr,rgb);
            if(io.value!=0||io.p!=io.end)throw 1;
        })?0:3;
    } catch(...){return 3;}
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
            int rc=dic_tur_encode(mode,threads,w,h,rgb,out,size);
            if(rc==0)std::memcpy(*out,"DIC1",4);
            return rc;
        }
        const int count=std::min({8,h,int(n/74000+1)});
        Fits table{};
        if(!train(table,w,h,count,threads,rgb))return 2;
        std::vector<Encoder> strips(count);
        if(!parallel(threads,count,[&](int j){
            auto& io=strips[j];
            io.bytes.reserve(n/count*5/4+32);
            dictBand(io,table,w,h,j,count,rgb,nullptr);
            io.finish();
        })) return 2;
        const size_t begin=turHeader+coeffBytes;
        size_t length=begin+count*4;
        for(auto& stream:strips)length+=stream.bytes.size();
        auto* data=static_cast<uint8_t*>(std::malloc(length));
        if(!data)return 2;
        std::memcpy(data,"DIC1",4);
        put32(data+4,mode);put32(data+8,w);put32(data+12,h);
        data[16]=3;data[17]=uint8_t(count);data[18]=data[19]=0;
        auto* p=data+turHeader;
        for(auto& plane:table)for(auto& row:plane)for(auto v:row.coef) {
            *p++=uint8_t(v);*p++=uint8_t(uint16_t(v)>>8);
        }
        p+=4*count;
        for(int j=0;j<count;++j) {
            auto& stream=strips[j].bytes;
            put32(data+begin+4*j,uint32_t(stream.size()));
            std::memcpy(p,stream.data(),stream.size());p+=stream.size();
        }
        *out=data; *size=length;return 0;
    }catch(...){return 2;}
}
extern "C" int dic_decode_untagged(int threads,const uint8_t* src,size_t size,int w,int h,uint8_t* rgb) {
    return dic_decode_payload(threads,src,size,w,h,rgb);
}
extern "C" int dic_decode(int threads,const uint8_t* src,size_t size,int w,int h,uint8_t* rgb) {
    if(!src || !rgb || !valid(w,h) || threads<1 || threads>8 || size<turHeader ||
       std::memcmp(src,"DIC1",4) || get32(src+4)!=0 || get32(src+8)!=unsigned(w) ||
       get32(src+12)!=unsigned(h))return 1;
    return dic_decode_payload(threads,src,size,w,h,rgb);
}
extern "C" void dic_free(uint8_t* p){std::free(p);}
