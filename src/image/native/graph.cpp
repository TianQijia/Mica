// MGD1 uses a distinct bitstream from DIC1. Reuse its integer primitives,
// but train an image-specific ensemble on the GPU. No GPU access on decode.
#define fit_ada_encode mgd_ada_encode
#define fit_ada_decode mgd_ada_decode
#define fit_ada_free mgd_ada_free
#define fit_den_encode mgd_den_encode
#define fit_den_decode mgd_den_decode
#define fit_den_free mgd_den_free
#define fit_tur_encode mgd_tur_encode
#define fit_tur_decode mgd_tur_decode
#define fit_tur_free mgd_tur_free
#define fit_encode mgd_fit_encode
#define fit_decode mgd_fit_decode
#define fit_free mgd_fit_free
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

#include "learn.hpp"
#include <chrono>
namespace {
#ifdef SH_NO_CACHE
constexpr const char mgdMagic[]="MGX1"; // A research-only ablation, not a production stream
#else
constexpr const char mgdMagic[]="MGD1";
#endif
using clocktype=std::chrono::steady_clock;
thread_local double gpuTime=0,trainingTime=0;
thread_local int trainCount=0;
struct Feat {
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
            // Predict a color difference along a local color line. Use
            // reconstructed channels to downweight unrelated nearby edges.
            if(rough==0&&l==ur){ f[8]=f[9]=0; }
            else {
                const int offsets[]={-1,-d,-d-1,-d+1,-2,-2*d};
                int W=0,X=0,S=0,XX=0,XS=0,Y=0,YY=0,XY=0,YS=0;
                for(int j=0;j<6;++j) {
                    const int q=offsets[j];
                    const int x=g[q]-g[0],y=C==2?r[q]-r[0]:0;
                    const int u=(8192>>(j/2))/(16+x*x+y*y)+1;
                    const int z=a[q]-med;
                    W+=u; X+=u*x; S+=u*z; XX+=u*x*x; XS+=u*x*z;
                    if constexpr(C==2){Y+=u*y;YY+=u*y*y;XY+=u*x*y;YS+=u*y*z;}
                }
                int64_t den,num;
                if constexpr(C==2){
                    const int64_t xx=XX+160, yy=YY+160;
                    const int64_t v=xx*yy-int64_t(XY)*XY,b=X*yy-int64_t(Y)*XY,c=Y*xx-int64_t(X)*XY;
                    den=(W+1)*v-X*b-Y*c;num=v*S-b*XS-c*YS;
                }else{
                    den=int64_t(W+1)*(XX+160)-int64_t(X)*X;
                    num=int64_t(XX+160)*S-int64_t(X)*XS;
                }
                // With 6 taps, |x| <= 255, |y|, |z| <= 510.
                // W <= 1798; |8*num| < 5.5e18. Ridge terms make den > 0.
                f[8]=int(std::clamp<int64_t>(8*num/den,-4095,4095));
                f[9]=8*S/(W+1);
            }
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

// Feat sees y-3 through y+1 in the current strip. Keep those rows contiguous
// using the existing Samples padding. The next row is read only for green,
// which is already complete when predicting red. No strip reads its neighbor.
struct Window : Samples {
    explicit Window(int width):Samples(width,5){}
    // Planes already available in the interleaved input or decoded output.
    // Training has all three. During coding this is the current plane index.
    template<int planes>
    int line(int y,int height,const uint8_t* pixels) {
        const int slot=y%h,k=first(slot);
        if(y && !slot) {
            for(int c=0;c<3;c++){
                auto* top=rgb.data()+c*area+k-4;
                std::copy_n(top+(h-3)*d,3*d,top-3*d);
            }
        }
        if constexpr(planes>0) {
            const auto* row=pixels+size_t(y)*w*3;
            auto* g=rgb.data()+k;
            for(int x=0;x<w;x++) {
                g[x]=row[3*x+1];
                if constexpr(planes>=2)g[area+x]=int16_t(row[3*x]-g[x]);
                if constexpr(planes==3)g[2*area+x]=int16_t(row[3*x+2]-g[x]);
            }
            if constexpr(planes!=2) {
                if(y+1<height)for(int x=0;x<w;x++)g[d+x]=row[3*(w+x)+1];
                else std::fill_n(g+d,w,0);
            }
        }
        return k;
    }
};

template<int C>
void gather(const Samples& image,const uint8_t* rgb,int y,int first,int step,shlearn::Bins& rows){
    for(int x=(y*23)%step;x<image.w;x+=step){
        Feat a; a.get<C>(image,first+x);
        if(!a.rough && !a.eg && !a.f[3] && !a.f[4] && !a.f[5])continue;
        shlearn::Row r;
        for(int j=0;j<16;j++) r.x[j]=int16_t(a.f[j]);
        r.target=int16_t(rgb[3*(image.w*y+x)+rgbOrder[C]]-a.base);
        r.activity=int16_t(a.rough);
        rows[C*groups+a.bucketID].push_back(r);
    }
}
// Gather only causal descriptors, train on the current image and freeze
// quantized parameters BEFORE coding the first symbol of the final streams.
bool learn(Fits& model,int w,int h,int bands,int threads,const uint8_t* src){
    const auto start=clocktype::now();
    const int step=std::max(5,1+int(size_t(w)*h*3/640000));
    struct Batch{shlearn::Bins rows;};
    std::vector<Batch> batch(bands);
    if(!parallel(threads,bands,[&](int j){
        const int y=j*h/bands,rows=(j+1)*h/bands-y;
        const auto* pixels=src+y*w*3;
        Window image(w);
        for(int line=0;line<rows;line++){
            const int first=image.line<3>(line,rows,pixels);
            gather<0>(image,pixels,line,first,step,batch[j].rows);
            gather<1>(image,pixels,line,first,step,batch[j].rows);
            gather<2>(image,pixels,line,first,step,batch[j].rows);
        }
    }))return false;
    shlearn::Bins combined;
    trainCount=0;
    for(int k=0;k<3*groups;k++){
        size_t count=0;
        for(const auto& b:batch)count+=b.rows[k].size();
        trainCount+=int(count);
        combined[k].reserve(count);
        for(const auto& b:batch)combined[k].insert(combined[k].end(),b.rows[k].begin(),b.rows[k].end());
    }
    if(!trainCount)combined[0].push_back(shlearn::Row{});
    shlearn::Weight weights[shlearn::contexts];
    if(shlearn::fit(combined,weights,3,gpuTime))return false;
    for(int k=0;k<3*groups;k++)for(int j=0;j<16;j++)
        model[k/groups][k%groups].coef[j]=weights[k].w[j];
    trainingTime=std::chrono::duration<double,std::milli>(clocktype::now()-start).count();
    return true;
}
struct Entry {
    uint8_t last=0,hits=0;
    inline void update(int v){
        hits=uint8_t(last!=v ? 1:std::min(255,int(hits)+1));
        last=uint8_t(v);
    }
};

template<int C,class IO>
void dictPlane(IO& io,const Fits& table,int w,int h,const uint8_t* src,uint8_t* dst,int16_t* errors) {
    Window img(w);
    auto model=std::make_unique<DictionaryModel>();
    auto& [m,prob]=*model;
    const int d=img.d;
    auto* g=img.rgb.data();
    auto* r=g+img.area;
#ifndef SH_NO_CACHE
    std::vector<Entry> cache(C==1?256:65536);
#endif
    for(int y=0;y<h;y++)for(int x=0,first=img.line<C>(y,h,IO::writing?src:dst);x<w;x++) {
        const int k=first+x,pos=3*(y*w+x)+rgbOrder[C];

        Feat a;
        a.get<C>(img,k);
        const int delta=table[C][a.bucketID].predict(a.f);
        const int p=std::clamp(a.base+((delta+512)>>10),0,255);
        auto* e=errors+(y+1)*d+4+x;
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
        int magnitude=std::abs(value-p),mag=0;
        if(io.bit(prob[category][ctx][low],magnitude!=0))
            mag=1+m.mag[category][border][level].code(io,magnitude-1);
        int sign=0;
        if(mag>std::min(p,255-p))sign=p>=128;
        else if(mag){
#ifndef SH_NO_CACHE
            // Prefer the dictionary's direction, then the prior plane's error sign.
            const int direction=(entry.hits && v!=p) ? 1+(v<p) : (C&&e[0] ? 3+(e[0]>0) : 0);
#else
            const int direction=a.eg?1+(a.eg>0):a.base!=p?3+(a.base>p):0;
#endif
            auto& signModel=m.sign[direction][level/4][(((delta+512)&1023)*6)>>10][mag>1];
            sign=io.bit(signModel,value<p);
        }
        int result=p+(sign?-mag:mag);
        if(unsigned(result)>255u)throw 1;
        if constexpr(!IO::writing) dst[pos]=uint8_t(result);
        img.rgb[k+C*img.area]=int16_t(result-(C?img.rgb[k]:0));
        e[0]=int16_t(result-p);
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
    // The preceding plane's residual at the same position is still needed.
    std::vector<int16_t> errors(size_t(w+8)*(rows+1));
    dictPlane<0>(io,table,w,rows,src,dst,errors.data());
    dictPlane<1>(io,table,w,rows,src,dst,errors.data());
    dictPlane<2>(io,table,w,rows,src,dst,errors.data());
}
}

extern "C" double mgd_metric(int k) { return k==0?gpuTime:k==1?trainingTime:trainCount; }
extern "C" int mgd_encode(int mode,int threads,int w,int h,const uint8_t* rgb,uint8_t** out,size_t* size) {
    if(!out || !size) return 1;
    *out=nullptr;*size=0;
    if(!rgb || !valid(w,h) || mode || threads<1 || threads>8)return 1;
    try {

        const size_t n=size_t(w)*h;
        gpuTime=trainingTime=0;trainCount=0;
        if(n<1024){
            int rc=mgd_tur_encode(mode,threads,w,h,rgb,out,size);
            if(rc==0)std::memcpy(*out,mgdMagic,4);
            return rc;
        }
        const int count=std::min({8,h,int(n/74000+1)});
        Fits table{};
        if(!learn(table,w,h,count,threads,rgb))return 2;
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
        std::memcpy(data,mgdMagic,4);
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
extern "C" int mgd_decode(int threads,const uint8_t* src,size_t size,int w,int h,uint8_t* rgb) {
    if(!validHeader(mgdMagic,threads,src,size,w,h,rgb))return 1;
    return decodeBands<dictBand<Decoder>>(threads,src,size,w,h,rgb);
}
extern "C" void mgd_free(uint8_t* p){std::free(p);}
