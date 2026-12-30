// QCH1: independent scanline bands with reversible G, R-G, B-G prediction.
// Keep the reference CHR1's guide and entropy code in this translation unit.
#define chr_private_ada_encode qc_internal_ada_encode
#define chr_private_ada_decode qc_internal_ada_decode
#define chr_private_ada_free qc_internal_ada_free
#define chr_encode qc_internal_chr_encode
#define chr_decode qc_internal_chr_decode
#define chr_free qc_internal_chr_free
#include "chroma.cpp"
#undef chr_private_ada_encode
#undef chr_private_ada_decode
#undef chr_private_ada_free
#undef chr_encode
#undef chr_decode
#undef chr_free
#include "../../archive/codec_progress.hpp"
#include <atomic>
#include <memory>
#include <thread>

namespace {
constexpr int qcMaxBands=16;
constexpr size_t qcFixed=20;
int stripCount(int mode,int w,int h) {
    const int cap[]={6,4,8};
    const int unit[]={245000,350000,180000};
    return std::min({h,cap[mode],std::max(1,(w*h+unit[mode]/2)/unit[mode])});
}

// Each ticket refers to a disjoint, nonempty row interval. The stream does
// not depend on the number of available threads or the completion order.
template<class Job>
bool qcDispatch(int count,int threads,Job&& job){
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
    try { for(int i=0;i<count;++i) job(i); } catch(...) { return false; }
    return true;
#else
    std::atomic<int> ticket{0};
    std::atomic<bool> failed{false};
    const auto worker=[&](){
        try {
            while(!failed.load(std::memory_order_relaxed)) {
                int i=ticket.fetch_add(1,std::memory_order_relaxed);
                if(i>=count)break;
                job(i);
            }
        } catch (...) { failed=true; }
    };
    std::array<std::thread,7> pool;
    try {
        for(int i=1;i<std::min(threads,count);++i)pool[i-1]=std::thread(worker);
    } catch (...) { /* Caller drains remaining tickets. */ }
    worker();
    for(auto& t:pool)if(t.joinable())t.join();
    return !failed;
#endif
}

template<int N> struct alignas(64) QFilter {
    double weights[N]{},P[N][N]{};
    QFilter(){for(int j=0;j<N;++j)P[j][j]=.04;}
    double predict(const double* f) const {
        double ans=0;
        for(int j=0;j<N;++j)ans+=f[j]*weights[j];
        return ans;
    }
    void learn(double delta,const double* f,double drift){
        double u[N]{};
        for(int k=0;k<N;++k)
            for(int j=0;j<N;++j)u[j]+=f[k]*P[k][j];
        double p=1+std::abs(delta)*4;
        for(int j=0;j<N;++j)p+=f[j]*u[j];
        const double r=1/p;
        for(int j=0;j<N;++j){
            const double a=r*u[j];
            weights[j]+=a*delta;
            for(int k=0;k<N;++k)P[j][k]-=a*u[k];
            P[j][j]+=drift;
        }
    }
};

// A dual trial can spend most of its time in QCH1. Capture the caller's
// callback before dispatching the strips, which join before the call returns.
struct QcRows {
    int total;
    shp::CodecProgress* sink=shp::currentCodecProgress;
    std::atomic<int> done{0};
    void completed(int y,int height) {
        if(!sink || (y%8 && y!=height))return;
        const int rows=y%8?y%8:8;
        const int count=done.fetch_add(rows,std::memory_order_relaxed)+rows;
        sink->send("QCH1",double(count)/total);
    }
};

template<int N,int Radius,bool Dual,class IO>
void qcProcess(IO& io,int width,int height,const uint8_t* src,uint8_t* dst,QcRows& rows) {
    const int d=width+8;
    const size_t len=size_t(d)*(height+8);
    std::vector<int16_t> green(len),red(len),ch(len),err(len);
    const int order[]={1,0,2};
    for(int c=0;c<3;++c){
        std::vector<QFilter<N>> primary(192),secondary(Dual?36:0);
        double history[192][2]{};
        auto coder=std::make_unique<Coder>();
        std::fill(ch.begin(),ch.end(),0);
        std::fill(err.begin(),err.end(),0);
        for(int y=0;y<height;rows.completed(++y,height))for(int x=0;x<width;++x){
            const int pos=3*(y*width+x)+order[c],k=(y+4)*d+x+4;
            const auto *a=ch.data()+k,*e=err.data()+k,*g=green.data()+k,*r=red.data()+k;
            const int l=a[-1],t=a[-d],ul=a[-d-1],ur=a[-d+1];
            const int med=median3(l,t,ul),base=g[0]+med;
            const int ax=std::abs(t-ul)+std::abs(l-a[-2]);
            const int ay=std::abs(l-ul)+std::abs(t-a[-2*d]);
            const int rough=ax+ay;
            const int shape=ax>2*ay?0:ay>2*ax?1:(l-ul)*(t-ul)>0?2:3;
            const int texture=rough>64?3:rough>24?2:rough>6?1:0;
            const int eg=g[0]-median3(g[-1],g[-d],g[-d-1]);
            const int mid=l==med?1:t==med?2:0;
            const int clip=base>=250||base<=5;
            const int id=shape+4*(texture+4*(mid+3*clip+6*(std::abs(eg)>6)));
            QFilter<N>& f=primary[id];
            double X[24]={
                double(l-med),double(t-med),double(ul-med),double(ur-med),
                double(l-a[-2]),double(t-a[-2*d]),double(e[-1]),double(e[-d]),
                double(t-a[-2*d-1]),double(t-a[-2*d+1]),double(ul-a[-d-2]),double(ur-a[-d+2]),
                double(e[-d-1]),double(e[-d+1]),double(e[-2]),double(e[-2*d]),
                double(a[-3]-l),double(a[-3*d]-t),double(a[-2*d-2]-ul),double(a[-2*d+2]-ur),
                double(a[-d-3]-ul),double(a[-d+3]-ur),double(a[-3*d+1]-ur),1.
            };
            if(c) {
                Local z=guide(a,g,r,d,med,Radius,8);
                X[4]=z.mean; X[5]=z.fit; X[8]=z.near; X[9]=z.agree;
                X[10]=g[0]-g[-1]; X[11]=g[0]-g[-d]; X[12]=r[0]-r[-1]; X[13]=r[0]-r[-d];
                X[14]=std::clamp(base,0,255)-base;
                X[15]=median3(l+g[-1],t+g[-d],ul+g[-d-1])-base;
                if constexpr(N>16) {
                    X[16]=g[0]-g[d]; X[17]=g[0]-g[1]; X[18]=r[0]-r[d]; X[19]=r[0]-r[1];
                    Local z2=guide(a,g,r,d,med,2,512);
                    X[20]=z2.mean; X[21]=z2.fit; X[22]=z2.near; X[23]=z2.agree;
                }
            }
            const int orient=(std::abs(eg)>2)+2*(std::abs(eg)>18);
            const int ax2=c?std::abs(g[0]-g[-1])+std::abs(g[0]-g[1]):std::abs(t-ul)+std::abs(t-ur);
            const int ay2=c?std::abs(g[0]-g[-d])+std::abs(g[0]-g[d]):std::abs(l-ul)+std::abs(t-a[-2*d]);
            const int label=(ax2>ay2*2?1:ay2>ax2*2?2:0)+3*(orient+4*mid);
            const double first=base+f.predict(X);
            const double second=Dual?base+secondary[label].predict(X):first;
            if(!std::isfinite(first)||!std::isfinite(second)||std::abs(first)>1e7||std::abs(second)>1e7)throw 1;
            const double weight=Dual?std::clamp((history[id][0]+4)/(history[id][1]+8),.05,.95):0.;
            const double predicted=first+(second-first)*weight;
            const int q=int(std::clamp(predicted,-16.,271.)*1024);
            int activity=(std::abs(e[-1])+std::abs(e[-d]))*4+
                2*(std::abs(e[-d-1])+std::abs(e[-d+1]))+rough;
            activity+=int(std::abs(first-second)*4)+std::abs(base-(q+512)/1024)*4;
            const int value=coder->transfer(io,IO::writing?src[pos]:0,q,base,eg,activity,l==t&&l==ul);
            if constexpr(!IO::writing)dst[pos]=uint8_t(value);
            ch[k]=value-g[0];
            err[k]=value-std::clamp((q+512)/1024,0,255);
            f.learn(value-first,X,4e-7);
            if constexpr(Dual){
                const double diff=second-first;
                const double norm=1./(1+std::abs(value-predicted)*4+std::abs(diff));
                history[id][0]=.99*history[id][0]+diff*(value-first)*norm;
                history[id][1]=.99*history[id][1]+diff*diff*norm;
                secondary[label].learn(value-second,X,8e-6);
            }
        }
        if(c==0)green.swap(ch);
        if(c==1)red.swap(ch);
    }
}

template<class IO>
void qcBand(IO& io,int mode,int w,int h,const uint8_t* src,uint8_t* dst,QcRows& rows) {
    if(mode==0)qcProcess<16,2,true>(io,w,h,src,dst,rows);
    if(mode==1)qcProcess<24,3,true>(io,w,h,src,dst,rows);
    if(mode==2)qcProcess<12,2,false>(io,w,h,src,dst,rows);
}
}

extern "C" int qc_encode(int mode,int threads,int w,int h,const uint8_t* rgb,uint8_t** out,size_t* size) {
    if(!out||!size)return 1;
    *out=nullptr; *size=0;
    if(!rgb||!valid(w,h)||unsigned(mode)>2||threads<1||threads>8)return 1;
    try {
        const int count=stripCount(mode,w,h);
        std::vector<Encoder> result(count);
        QcRows rows{3*h};
        if(!qcDispatch(count,threads,[&](int i){
            const int y=i*h/count,height=(i+1)*h/count-y;
            auto& io=result[i];
            io.bytes.reserve(size_t(w)*height*5/4+32);
            qcBand(io,mode,w,height,rgb+3*size_t(y)*w,nullptr,rows);
            io.finish();
        }))return 2;
        size_t total=qcFixed+count*4;
        for(const auto& io:result){
            if(io.bytes.size()>UINT32_MAX||total>SIZE_MAX-io.bytes.size())return 2;
            total+=io.bytes.size();
        }
        auto* data=static_cast<uint8_t*>(std::malloc(total));
        if(!data)return 2;
        std::memcpy(data,"QCH1",4);
        put32(data+4,unsigned(mode));put32(data+8,w);put32(data+12,h);put32(data+16,count);
        size_t offset=qcFixed+count*4;
        for(int i=0;i<count;++i){
            const auto& block=result[i].bytes;
            put32(data+qcFixed+i*4,uint32_t(block.size()));
            std::memcpy(data+offset,block.data(),block.size());
            offset+=block.size();
        }
        *out=data;*size=total;
        return 0;
    } catch(...){return 2;}
}
extern "C" int qc_decode(int threads,const uint8_t* src,size_t size,int w,int h,uint8_t* rgb) {
    if(!src||!rgb||!valid(w,h)||threads<1||threads>8||size<qcFixed||
       std::memcmp(src,"QCH1",4)||get32(src+4)>2||get32(src+8)!=unsigned(w)||get32(src+12)!=unsigned(h))return 1;
    const int mode=int(get32(src+4));
    const int count=stripCount(mode,w,h);
    if(get32(src+16)!=unsigned(count)||size<qcFixed+count*4)return 1;
    std::array<size_t,qcMaxBands+1> offsets{};
    offsets[0]=qcFixed+count*4;
    for(int i=0;i<count;++i){
        const size_t n=get32(src+qcFixed+4*i);
        if(n<5||n>size-offsets[i]||src[offsets[i]]!=0)return 1;
        offsets[i+1]=offsets[i]+n;
    }
    if(offsets[count]!=size)return 1;
    QcRows rows{3*h};
    return qcDispatch(count,threads,[&](int i){
        const int y=i*h/count,height=(i+1)*h/count-y;
        Decoder io(src+offsets[i],offsets[i+1]-offsets[i]);
        qcBand(io,mode,w,height,nullptr,rgb+3*size_t(y)*w,rows);
        if(io.p!=io.end||io.value!=0)throw 1;
    })?0:3;
}
extern "C" void qc_free(uint8_t* p){std::free(p);}
