// FIT1. Fit fixed, image-specific context predictors at the encoder.
// Keep all saved coefficients in the stream and use only integers at decode.
#define tur_private_ada_encode fit_ada_encode
#define tur_private_ada_decode fit_ada_decode
#define tur_private_ada_free fit_ada_free
#define tur_private_den_encode fit_den_encode
#define tur_private_den_decode fit_den_decode
#define tur_private_den_free fit_den_free
#define tur_encode fit_tur_encode
#define tur_decode fit_tur_decode
#define tur_free fit_tur_free
#include "turbo.cpp"
#undef tur_encode
#undef tur_decode
#undef tur_free
#undef tur_private_ada_encode
#undef tur_private_ada_decode
#undef tur_private_ada_free
#undef tur_private_den_encode
#undef tur_private_den_decode
#undef tur_private_den_free
#include <cmath>
#include "payload.hpp"

namespace {
struct DictionaryModel {
    FastModel model;
    Frequency prob[4][12][27];
};
constexpr int K=16, groups=32;
using Fits=std::array<std::array<Predictor,groups>,3>;
constexpr size_t coeffBytes=3*groups*K*2;
constexpr int rgbOrder[]={1,0,2};
struct Normal {
    double m[K][K+1]{};
    void add(const int* x,int y,double weight) {
        for(int j=0;j<K;++j){
            const double s=weight*x[j];
            for(int i=j;i<K;++i)m[j][i]+=s*x[i];
            m[j][K]+=s*y;
        }
    }
    void merge(const Normal& rhs) {
        for(int j=0;j<K;++j)for(int i=j;i<=K;++i)m[j][i]+=rhs.m[j][i];
    }
    void solve(Predictor& pred) {
        // Ridge regularization makes the normal matrix positive definite.
        for(int j=0;j<K;++j) m[j][j]+=96.;
        for(int j=0;j<K;++j) {
            const double inv=1./m[j][j];
            for(int k=j+1;k<K;++k) {
                double factor=m[j][k]*inv;
                for(int i=k;i<=K;++i)m[k][i]-=factor*m[j][i];
            }
        }
        double a[K]{};
        for(int j=K-1;j>=0;--j) {
            double rhs=m[j][K];
            for(int i=j+1;i<K;++i)rhs-=a[i]*m[j][i];
            a[j]=rhs/m[j][j];
            pred.coef[j]=int16_t(std::lround(std::clamp(a[j]*1024.,-3072.,3072.)));
        }
    }
};

struct Samples {
    int w,h,d;
    size_t area;
    std::vector<int16_t> rgb;
    Samples(int width,int height):w(width),h(height),d(w+8),area(size_t(d)*(h+8)),rgb(area*3){}
    int first(int y) const{return (y+4)*d+4;}
};
#include "sample_window.hpp"

// The same descriptor is computed for sparse encoder training samples and
// for the final coding pass. No current or future channel value is needed.
constexpr auto guideWeights=[] {
    std::array<std::array<uint16_t,766>,2> tab{};
    for(int i=0;i<766;++i) {
        tab[0][i]=2048/(i+2);
        tab[1][i]=1024/(i+2);
    }
    return tab;
}();
struct Features {
    static constexpr int step=7,shift=13;
    bool useSample() const {return true;}
    int base,rough,edge,bucketID,eg,med;
    int f[K];
    bool flat;
    template<int C>
    inline void get(const Samples& img,int k) {
        const int d=img.d;
        const int16_t *g=img.rgb.data()+k,*r=g+img.area,*a=g+C*img.area;
        int l=a[-1],t=a[-d],ul=a[-d-1],ur=a[-d+1];
        med=std::clamp(l+t-ul,std::min(l,t),std::max(l,t));
        base=med+(C?g[0]:0);
        flat=l==t&&ul==t;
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
            // Prior planes supply chromatic distances without extra side data.
            // Two spatial scales distinguish orthogonal from diagonal taps.
            const int vals[]={l,t,ul,ur},offsets[]={-1,-d,-d-1,-d+1};
            int sum=0,weight=0,closest=0,best=0;
            for(int j=0;j<4;++j) {
                const int q=offsets[j];
                const int dist=std::abs(g[0]-g[q])+(C==2?std::abs(r[0]-r[q]):0);
                const int u=guideWeights[j>>1][dist];
                if(u>best) {closest=vals[j];best=u;}
                sum+=u*vals[j];weight+=u;
            }
            f[8]=sum/weight-med;f[9]=closest-med;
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

using Stats=std::array<std::array<Normal,groups>,3>;
template<int C,class Descriptor>
void sample(const Samples& img,const uint8_t* src,const Fits& table,Stats& stats,int iteration,int y,int first) {
    for(int x=(y*Descriptor::shift)%Descriptor::step;x<img.w;x+=Descriptor::step) {
        Descriptor a;
        a.template get<C>(img,first+x);
        if(!a.useSample())continue;
        int target=src[3*(y*img.w+x)+rgbOrder[C]]-a.base;
        int delta=table[C][a.bucketID].predict(a.f);
        const double weight=iteration ? 1./(1.+std::abs(target-delta/1024.)) : 1./(1.+a.rough*.05);
        stats[C][a.bucketID].add(a.f,target,weight);
    }
}
template<class Descriptor=Features>
bool train(Fits& table,int w,int h,int count,int threads,const uint8_t* src) {
    // FIT1 and DIC1 sample one position in seven, SPD1 one in seventeen.
    // Each plane owns its own sums. Interleave the planes by row without
    // changing the order of additions within any normal matrix.
    for(int iteration=0;iteration<2;++iteration) {
        std::vector<Stats> stats(count);
        if(!parallel(threads,count,[&](int i) {
            int y=i*h/count,rows=(i+1)*h/count-y;
            const auto* pixels=src+y*w*3;
            Window img(w);
            for(int line=0;line<rows;++line){
                const int first=img.line<3>(line,rows,pixels);
                sample<0,Descriptor>(img,pixels,table,stats[i],iteration,line,first);
                sample<1,Descriptor>(img,pixels,table,stats[i],iteration,line,first);
                sample<2,Descriptor>(img,pixels,table,stats[i],iteration,line,first);
            }
        }))return false;
        for(int c=0;c<3;c++)for(int j=0;j<groups;j++) {
            Normal sum;
            for(const auto& s:stats)sum.merge(s[c][j]);
            sum.solve(table[c][j]);
        }
    }
    return true;
}
// FIT1 and DIC1 use only the left residual and three above it. Each plane
// starts from zeros. The side padding is never written, even after a wrap.
struct SpatialErrors {
    std::vector<int16_t> current,above;
    explicit SpatialErrors(int width):current(width+2),above(width+2){}
    void next(){current.swap(above);}
    int energy(int x,int rough,int delta) const {
        return rough+4*(std::abs(current[x])+std::abs(above[x+1])+std::abs(delta))+
                     2*(std::abs(above[x])+std::abs(above[x+2]));
    }
};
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
            int rc=fit_tur_encode(mode,threads,w,h,rgb,out,size);
            if(rc==0)std::memcpy(*out,"FIT1",4);
            return rc;
        }
        const int count=std::min({8,h,int(n/74000+1)});
        Fits table{};
        if(!train(table,w,h,count,threads,rgb))return 2;
        std::vector<Encoder> strips(count);
        if(!parallel(threads,count,[&](int j){
            auto& io=strips[j];
            io.bytes.reserve(n/count*5/4+32);
            fittedBand(io,table,w,h,j,count,rgb,nullptr);
            io.finish();
        })) return 2;
        const size_t begin=turHeader+coeffBytes;
        size_t length=begin+count*4;
        for(auto& stream:strips)length+=stream.bytes.size();
        auto* data=static_cast<uint8_t*>(std::malloc(length));
        if(!data)return 2;
        std::memcpy(data,"FIT1",4);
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
namespace {
// FIT1 and all dictionary variants share the band layout and TUR1 fallback.
template<auto readBand>
int decodeBands(int threads,const uint8_t* src,size_t size,int w,int h,uint8_t* rgb) {
    if(size<turHeader)return 1;
    try {
        if(src[16]<3)return turboPayload(threads,src,size,w,h,rgb);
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
            readBand(io,table,w,h,j,count,nullptr,rgb);
            if(io.value!=0||io.p!=io.end)throw 1;
        })?0:3;
    } catch(...){return 3;}
}
}
// Only the standalone FIT1 translation unit supplies the wrapper entry point.
#ifndef fit_decode
int shcodec::fittedPayload(int threads,const uint8_t* src,size_t size,int w,int h,uint8_t* rgb) {
    return decodeBands<fittedBand<Decoder>>(threads,src,size,w,h,rgb);
}
#endif
extern "C" int fit_decode(int threads,const uint8_t* src,size_t size,int w,int h,uint8_t* rgb) {
    if(!validHeader("FIT1",threads,src,size,w,h,rgb))return 1;
    return decodeBands<fittedBand<Decoder>>(threads,src,size,w,h,rgb);
}
extern "C" void fit_free(uint8_t* p){std::free(p);}
