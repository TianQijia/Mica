// SPD1: reduced-cost 16-tap per-image regression with four nonlinear guide weights.
// Reuses FIT1's deterministic fixed-point dot product and TUR1's palette/ink paths.
#define fit_ada_encode spd_ada_encode
#define fit_ada_decode spd_ada_decode
#define fit_ada_free spd_ada_free
#define fit_den_encode spd_den_encode
#define fit_den_decode spd_den_decode
#define fit_den_free spd_den_free
#define fit_tur_encode spd_tur_encode
#define fit_tur_decode spd_tur_decode
#define fit_tur_free spd_tur_free
#define fit_encode spd_fit_encode
#define fit_decode spd_fit_decode
#define fit_free spd_fit_free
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
constexpr auto nearWeight=[] {
    std::array<std::array<uint16_t,766>,2> tab{};
    for(int i=0;i<766;i++) {
        tab[0][i]=8192/(i*i+8)+1;
        tab[1][i]=4096/(i*i+8)+1;
    }
    return tab;
}();
struct QuickFeatures {
    int base,rough,edge,bucketID,eg,med;
    int f[K];
    bool flat;
    template<int C>
    __attribute__((always_inline)) inline void get(const Samples& img,int k) {
        const int d=img.d;
        const int16_t *g=img.rgb.data()+k,*r=g+img.area,*a=g+C*img.area;
        int l=a[-1],t=a[-d],ul=a[-d-1],ur=a[-d+1];
        med=std::clamp(l+t-ul,std::min(l,t),std::max(l,t));
        base=med+(C?g[0]:0);
        flat=((l^t)|(t^ul))==0;
        eg=C?g[0]-std::clamp<int>(g[-1]+g[-d]-g[-d-1],std::min(g[-1],g[-d]),std::max(g[-1],g[-d])):0;
        const int ax=std::abs(l-a[-2])+std::abs(t-ul),ay=std::abs(t-a[-2*d])+std::abs(l-ul);
        rough=ax+ay;
        edge=ax>ay*2 ? 0:ay>ax*2 ? 1:(l-ul)*(t-ul)>0?2:3;
        int texture=(rough>4)+(rough>24)+(rough>80);
        bucketID=edge+4*(texture+4*(base>249||base<6));
        f[0]=l-med; f[1]=t-med; f[2]=ul-med; f[3]=ur-med;
        f[4]=l-a[-2]; f[5]=t-a[-2*d]; f[6]=t-a[-2*d-1]; f[7]=t-a[-2*d+1];
        f[8]=ul-a[-d-2]; f[9]=ur-a[-d+2];
        if constexpr(C==0) {
            f[10]=l-a[-3]; f[11]=t-a[-3*d]; f[12]=ul-a[-2*d-2]; f[13]=ur-a[-2*d+2];
            f[14]=ul-a[-d-3]; f[15]=ur-a[-d+3];
        } else {
            // Distance never exceeds 255 in G, plus 510 in R-G. Sum of four
            // weighted taps is at most 4*1025*510, scaled by 8 in signed 32 bits.
            const int offsets[]={-1,-d,-d-1,-d+1};
            int sum=0,weight=0;
            for(int j=0;j<4;++j) {
                const int q=offsets[j];
                const int dist=std::abs(g[0]-g[q])+(C==2?std::abs(r[0]-r[q]):0);
                const int u=nearWeight[j>>1][dist];
                sum+=u*(a[q]-med); weight+=u;
            }
            f[8]=8*sum/weight;
            f[9]=C==2 ? (r[0]-r[-d-1]) : g[0]-g[1+d];
            f[6]=std::clamp(base,0,255)-base;
            const int L=l+g[-1],T=t+g[-d],D=ul+g[-d-1];
            f[7]=std::clamp(L+T-D,std::min(L,T),std::max(L,T))-base;
            bucketID=edge+4*(int(rough>15)+2*((base>249||base<6)+2*(std::abs(eg)>4)));
            f[10]=g[0]-g[-1]; f[11]=g[0]-g[-d];
            f[12]=g[0]-g[-d-1]; f[13]=g[0]-g[-d+1];
            f[14]=C==2?r[0]-r[-1]:g[0]-g[1];f[15]=C==2?r[0]-r[-d]:g[0]-g[d];
        }
    }
};


template<int C>
void quickSample(const Samples& img,const uint8_t* src,const Fits& table,Stats& stats,int iteration) {
    for(int y=0;y<img.h;++y) for(int x=(y*23)%17;x<img.w;x+=17) {
        QuickFeatures a;
        a.get<C>(img,img.first(y)+x);
        if(!a.rough && !a.eg && !a.f[3])continue;
        int target=src[3*(y*img.w+x)+rgbOrder[C]]-a.base;
        int delta=table[C][a.bucketID].predict(a.f);
        const double weight=iteration ? 1./(1.+std::abs(target-delta/1024.)) : 1./(1.+a.rough*.05);
        stats[C][a.bucketID].add(a.f,target,weight);
    }
}
bool quickTrain(Fits& table,int w,int h,int count,int threads,const uint8_t* src) {
    // Accumulate deterministic strip statistics on 1 in 17 locations. First
    // fit emphasizes smooth areas, then apply one robust IRLS update.
    for(int iteration=0;iteration<2;++iteration) {
        std::vector<Stats> stats(count);
        if(!parallel(threads,count,[&](int i) {
            int y=i*h/count,rows=(i+1)*h/count-y;
            const auto* pixels=src+y*w*3;
            Samples img(w,rows);
            img.fill(pixels);
            quickSample<0>(img,pixels,table,stats[i],iteration);
            quickSample<1>(img,pixels,table,stats[i],iteration);
            quickSample<2>(img,pixels,table,stats[i],iteration);
        }))return false;
        for(int c=0;c<3;c++)for(int j=0;j<groups;j++) {
            Normal sum;
            for(const auto& s:stats)sum.merge(s[c][j]);
            sum.solve(table[c][j]);
        }
    }
    return true;
}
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

        QuickFeatures a;
        a.get<C>(img,k);
        const int delta=table[C][a.bucketID].predict(a.f);
        const int p=std::clamp(a.base+((delta+512)>>10),0,255);
        const auto* e=errors+k;
        const int energy=a.rough+4*(std::abs(e[-1])+std::abs(e[-d])+std::abs(a.base-p))+
                         2*(std::abs(e[-d-1])+std::abs(e[-d+1]));
        // e[0] still contains the residual in the previous decoded plane.
        const int level=bucket(energy),cross=C?std::abs(e[0])+std::abs(a.eg):0;
        const int category=(cross>0)+(cross>5)+(cross>20);
        const int border=(p==0||p==255)?1:(C?(p<5||p>250):a.flat)?2:0;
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
        int magnitude=std::abs(value-p),result=p;
        if(io.bit(prob[category][ctx][low],magnitude!=0)){
            int mag=1+m.mag[category][border][level].code(io,magnitude-1);
            int sign=0;
            if(mag>std::min(p,255-p))sign=p>=128;
            else {
#ifndef SH_NO_CACHE
                // Prefer the dictionary's direction, then the prior plane's error sign.
                const int direction=(entry.hits && v!=p) ? 1+(v<p) : (C&&e[0] ? 3+(e[0]>0) : 0);
#else
                const int direction=a.eg?1+(a.eg>0):a.base!=p?3+(a.base>p):0;
#endif
                auto& signModel=m.sign[direction][level/4][(((delta+512)&1023)*6)>>10][mag>1];
                sign=io.bit(signModel,value<p);
            }
            result=p+(sign?-mag:mag);
        }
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
}

extern "C" int spd_encode(int mode,int threads,int w,int h,const uint8_t* rgb,uint8_t** out,size_t* size) {
    if(!out || !size) return 1;
    *out=nullptr;*size=0;
    if(!rgb || !valid(w,h) || mode || threads<1 || threads>8)return 1;
    try {

        const size_t n=size_t(w)*h;
        Palette palette;
        if(n<65536 || choose(rgb,n) || palette.collect(rgb,n)) {
            int rc=spd_tur_encode(mode,threads,w,h,rgb,out,size);
            if(rc==0)std::memcpy(*out,"SPD1",4);
            return rc;
        }
        const int count=std::min({8,h,int(n/74000+1)});
        Fits table{};
        if(!quickTrain(table,w,h,count,threads,rgb))return 2;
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
        std::memcpy(data,"SPD1",4);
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
extern "C" int spd_decode(int threads,const uint8_t* src,size_t size,int w,int h,uint8_t* rgb) {
    if(!src || !rgb || !valid(w,h) || threads<1 || threads>8 || size<turHeader ||
       std::memcmp(src,"SPD1",4) || get32(src+4)!=0 || get32(src+8)!=unsigned(w) ||
       get32(src+12)!=unsigned(h))return 1;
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
extern "C" void spd_free(uint8_t* p){std::free(p);}
