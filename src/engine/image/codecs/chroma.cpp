// CHR1 uses the frozen ADA2 binary range engine only.
#include "common/chroma_model.hpp"
#include "../../common/codec_progress.hpp"

using namespace shcodec;
namespace {
constexpr int D=40;
// 40-variable recursive least squares. Increasing the observation variance
// for large residuals keeps a single hard edge from moving the whole model.
struct Filter {
    double w[D]={};
    double P[D][D]={};
    Filter(){ for(int j=0;j<D;++j)P[j][j]=0.04; }
    double predict(const double* x) const {
        double s=0;
        for(int j=0;j<D;++j) s+=w[j]*x[j];
        return s;
    }
    void learn(double delta, const double* x, double penalty, double drift) {
        double u[D]={};
        for(int k=0;k<D;++k)
            for(int j=0;j<D;++j) u[j]+=x[k]*P[k][j];
        for(int j=0;j<D;++j) penalty+=x[j]*u[j];
        const double r=1.0/penalty;
        for(int j=0;j<D;++j) {
            w[j]+=delta*(r*u[j]);
            const double a=r*u[j];
            for(int k=0;k<D;++k) P[j][k]-=a*u[k];
            P[j][j]+=drift;
        }
    }
};

template<class IO>
void process(IO& io,int width,int height,const uint8_t*src,uint8_t*dst) {
    const int stride=width+14;
    const size_t length=size_t(stride)*(height+14);
    // G is completed first. R-G can then consult the full green plane;
    // B-G additionally sees the full R-G plane, even right and below.
    std::vector<int16_t> green(length), red(length), ch(length), err(length);
    shp::CodecWork rows("CHR1",width,height);
    int d=stride;
    const int order[]={1,0,2};
    for(int c=0;c<3;++c) {
        std::vector<Filter> experts(4*4*6*3), banks(36);
        double history[288][2]={};
        auto enc=std::make_unique<Coder>();
        std::fill(ch.begin(),ch.end(),0);
        std::fill(err.begin(),err.end(),0);
        for(int y=0;y<height;++y,rows.advance(width)) for(int x=0;x<width;x++){
            int k=(y+7)*stride+x+7;
            const size_t pos=(size_t(y)*width+x)*3+order[c];
            const auto *a=ch.data()+k, *e=err.data()+k;
            const auto *g=green.data()+k, *r=red.data()+k;
            const int l=a[-1],t=a[-d],ul=a[-d-1],ur=a[-d+1];
            const int med=median3(l,t,ul),base=g[0]+med;
            const int ax=std::abs(t-ul)+std::abs(l-a[-2]);
            const int ay=std::abs(l-ul)+std::abs(t-a[-2*d]);
            const int rough=ax+ay;
            const int shape=ax>2*ay?0:ay>2*ax?1:(l-ul)*(t-ul)>0?2:3;
            const int texture=rough>64?3:rough>24?2:rough>6?1:0;
            const int eg=g[0]-median3(g[-1],g[-d],g[-d-1]);
            const int middle=l==med?1:t==med?2:0;
            const int clip=base>=250||base<=5;
            // The first bank specializes by edge, texture and saturation.
            const int id=shape+4*(texture+4*(middle+3*clip+6*(std::abs(eg)>6)));
            Filter& f=experts[id];
            Local local{};
            if(c) local=guide(a,g,r,d,med,3,8);
            double X[D]={
                double(l-med),double(t-med),double(ur-med),double(ul-med),
                double(l-a[-2]),double(t-a[-d*2]),double(t-a[-2*d-1]),double(t-a[-2*d+1]),
                double(ul-a[-d-2]),double(ur-a[-d+2]),double(e[-1]),double(e[-d]),
                double(e[-d-1]),double(e[-d+1]),double(e[-2]),double(e[-d*2]),
                double(g[0]-g[-1]),double(g[0]-g[-d]),double(g[0]-g[-d-1]),double(g[0]-g[-d+1]),
                double(r[0]-r[-1]),double(r[0]-r[-d]),double(r[0]-r[-d-1]),1.
            };
            X[24]=local.mean; X[25]=local.fit; X[26]=local.near; X[27]=local.agree;
            X[28]=g[0]-g[d]; X[29]=g[0]-g[1]; X[30]=r[0]-r[d]; X[31]=r[0]-r[1];
            if(c){
                const auto local2=guide(a,g,r,d,med,2,512);
                X[32]=local2.mean;X[33]=local2.fit;X[34]=local2.near;X[35]=local2.agree;
                X[36]=std::clamp(base,0,255)-base;
                X[37]=median3(l+g[-1],t+g[-d],ul+g[-d-1])-base;
                X[38]=g[0]-g[d+1];
                X[39]=g[0]-g[d-1];
            } else {
                X[16]=a[-3]-l;X[17]=a[-3*d]-t;X[18]=a[-2*d-2]-ul;X[19]=a[-2*d+2]-ur;
                X[20]=a[-d-3]-ul; X[21]=a[-d+3]-ur;X[22]=a[-3*d+1]-ur;
                X[24]=a[-3*d-1]-ul;X[25]=a[-3*d-2]-ul; X[26]=a[-3*d+2]-ur;
                X[27]=a[-2*d-3]-ul;X[28]=a[-2*d+3]-ur;X[29]=e[-d-2];X[30]=e[-d+2];X[31]=e[-2*d-1];
                X[32]=a[-4*d]-t;X[33]=a[-4]-l; X[34]=a[-4*d-1]-ul;X[35]=a[-4*d+1]-ur;
                X[36]=a[-2*d-4]-ul;X[37]=a[-2*d+4]-ur;X[38]=a[-d-4]-ul;X[39]=a[-d+4]-ur;
            }
            // A second, faster adapting bank uses guidance-plane orientation.
            const int orient=(std::abs(eg)>2)+2*(std::abs(eg)>18);
            const int ax2=c?std::abs(g[0]-g[-1])+std::abs(g[0]-g[1]):std::abs(t-ul)+std::abs(t-ur);
            const int ay2=c?std::abs(g[0]-g[-d])+std::abs(g[0]-g[d]):std::abs(l-ul)+std::abs(t-a[-2*d]);
            const int flat=ax2>ay2*2?1:ay2>ax2*2?2:0;
            const int label=flat+3*(orient+4*middle);
            Filter& secondary=banks[label];
            const double first=base+f.predict(X),second=base+secondary.predict(X);
            if(!std::isfinite(first) || !std::isfinite(second) ||
               std::abs(first)>1e7 || std::abs(second)>1e7) throw 1;
            // Discounted least squares fits a per-context blend of both experts.
            const double weight=std::clamp((history[id][0]+4)/(history[id][1]+8),.05,.95);
            const double predicted=first+(second-first)*weight;
            const int q=int(std::clamp(predicted,-16.,271.)*1024);
            int activity=(std::abs(e[-1])+std::abs(e[-d]))*4+
                2*(std::abs(e[-d-1])+std::abs(e[-d+1]))+rough;
            const int spread=int(std::abs(first-second)*4);
            activity+=spread+std::abs(base-(q+512)/1024)*4;
            int value=0;
            if constexpr(IO::writing)value=src[pos];
            value=enc->transfer(io,value,q,base,eg,activity,l==t&&l==ul);
            if constexpr(!IO::writing)dst[pos]=value;
            ch[k]=value-g[0];
            err[k]=value-std::clamp((q+512)/1024,0,255);
            const double difference=second-first;
            const double norm=1./(1+std::abs(value-predicted)*4+std::abs(difference));
            history[id][0]=.99*history[id][0]+difference*(value-first)*norm;
            history[id][1]=.99*history[id][1]+difference*difference*norm;
            f.learn(value-first,X,1+std::abs(value-first)*4,4e-7);
            secondary.learn(value-second,X,1+std::abs(value-second)*4,8e-6);
        }
        if(c==0)green.swap(ch);
        if(c==1)red.swap(ch);
    }
}
}
extern "C" int chr_encode(int mode,int threads,int w,int h,const uint8_t* rgb,uint8_t** out,size_t* size) {
    (void)threads;
    if(!out || !size) return 1;
    *out=nullptr; *size=0;
    if(!rgb || !valid(w,h) || mode!=0) return 1;
    try {
        Encoder io;
        io.bytes.reserve(size_t(w)*h*5/4+header);
        io.bytes.resize(header);
        std::memcpy(io.bytes.data(),"CHR1",4);
        put32(io.bytes.data()+4,unsigned(mode));
        put32(io.bytes.data()+8,unsigned(w));
        put32(io.bytes.data()+12,unsigned(h));
        process(io,w,h,rgb,nullptr);
        io.finish();
        auto *result=static_cast<uint8_t*>(std::malloc(io.bytes.size()));
        if(!result) return 2;
        std::memcpy(result,io.bytes.data(),io.bytes.size());
        *out=result; *size=io.bytes.size();
        return 0;
    } catch (...) {return 2;}
}
extern "C" int chr_decode(int threads,const uint8_t* src,size_t size,int w,int h,uint8_t* rgb) {
    (void)threads;
    if(!src || !rgb || !valid(w,h) || size<header+5 || std::memcmp(src,"CHR1",4) ||
       get32(src+4)!=0 || get32(src+8)!=unsigned(w) || get32(src+12)!=unsigned(h) || src[header]!=0) return 1;
    try {
        Decoder io(src+header,size-header);
        process(io,w,h,nullptr,rgb);
        return io.p==io.end && io.value==0 ? 0 : 3;
    } catch (...) {return 3;}
}
extern "C" void chr_free(uint8_t* p) {std::free(p);}
