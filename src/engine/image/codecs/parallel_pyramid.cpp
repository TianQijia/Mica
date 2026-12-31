// PYF1 · eight independent arithmetic states. A barrier after every spatial pass
// ensures all interpolation neighbours are known before generating a new batch.
// Neural logits are calibrated online using only symbols decoded in this lane.
#include "common/pyramid_model.hpp"
#ifdef __APPLE__
#include <dispatch/dispatch.h>
#endif
#include <thread>
#include <memory>

using namespace shcodec;
using namespace shcodec::neural;
using namespace shcodec::pyramid;
namespace {
constexpr int Lanes=8;
constexpr size_t Front=16+Lanes*4;
template<class Fn>void for_lanes(Fn fn){
#ifdef __APPLE__
    dispatch_apply_f(Lanes,dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0),&fn,
                     [](void *ctx,size_t lane){(*static_cast<Fn*>(ctx))(int(lane));});
#elif defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
    for(int j=0;j<Lanes;j++)fn(j);
#else
    // Join the lanes already started even if a later thread creation fails.
    struct Workers {
        std::thread lanes[Lanes];
        ~Workers(){for(auto& t:lanes)if(t.joinable())t.join();}
    } workers;
    for(int j=0;j<Lanes;j++)workers.lanes[j]=std::thread(fn,j);
#endif
}
struct alignas(64) Calibrate{
    int32_t biases[3][32][32]{};
    Distribution low[3][32];
    // Common components all reconstruct the encoded grid in scan order.
    int last[3]={160,0,0};
    template<class IO>int predict(IO& io,int c,int pass,const int8_t* f,int p,int target,const int16_t* logit){
        if(!pass){
            int center=std::clamp(p+last[c]-(c==0?160:0),0,255);
            int d=((target-center+128)&255)-128;
            unsigned rank=unsigned(2*std::abs(d)-(d<0));
            unsigned decoded=low[c][0].code(io,rank);
            int v=B(center+((decoded&1)?-int((decoded+1)/2):int(decoded/2)));
            last[c]=v-(c?p:0);return v;
        }
        const int flat=std::abs(f[12])+std::abs(f[13])+std::abs(f[14])+std::abs(f[15]);
        const int smooth=flat==0?0:flat<48?1:flat<120?2:3;
        const int edge=p==255?0:p==0?1:(p<=12||p>=243)?2:3;
        const int k=smooth+edge*4+16*(pass<5);
        auto& bias=biases[c][k];
        int top=-100000, adjusted[29];U counts[29];
        for(int j=0;j<29;j++){
            adjusted[j]=int(logit[j])+(bias[j]>>8);
            top=std::max(top,adjusted[j]);
        }
        U sum=0;
        for(int j=0;j<29;j++){
            counts[j]=net.lookup[std::min(1024,top-adjusted[j])];
            sum+=counts[j];
        }
        Process<IO> stream{io,net};
        int x=stream.from_counts(counts,p,target);
        int sym=symbol(p,x);
        constexpr int factor=768;
        const int normalized=int((int64_t(factor)<<20)/sum);
        for(int j=0;j<29;j++){
            int correction=(int(counts[j])*normalized+(1<<19))>>20;
            bias[j]=std::clamp(bias[j]-correction+(j==sym?factor:0),-131072,131072);
        }
        return x;
    }
};
template<class IO>struct Work{
    int w,h;
    const B *src;B* dst;
    std::array<std::unique_ptr<IO>,Lanes> streams;
    Calibrate stats[Lanes];
    std::vector<int8_t> f;
    std::vector<int16_t> logits;
    std::vector<int> offsets;
    std::vector<B> predictions;
    shp::CodecWork progress{"PYF1",w,h};
    int n=0,c=0,pass=0,step=0;
    Work(int width,int height,const B* input,B* output):w(width),h(height),src(input),dst(output),
        f(Cap*48),logits(Cap*32),offsets(Cap),predictions(Cap){}
    inline void visit(int plane,int x,int y,int scale,int stage){
        c=plane;step=scale;pass=stage;
        offsets[n++]=y*w+x;
        if(n==Cap)flush();
    }
    void flush(){
        if(!n)return;
        for_lanes([&](int lane){
            for(int j=n*lane/Lanes;j<n*(lane+1)/Lanes;j++){
                int y=offsets[j]/w;
                auto *features=f.data()+j*48;
                predictions[j]=B(describe(src,w,h,c,offsets[j]-y*w,y,step,pass,features));
                if(!gpu && pass) {
                    int16_t t[48],u[48];net.a.eval(features,t,9,true);net.b.eval(t,u,10,true);
                    net.c.eval(u,logits.data()+j*32,11,false);
                }
            }
        });
#if defined(SH_METAL) || defined(SH_D3D11)
        if(gpu && pass && shpyr::eval(f.data(),logits.data(),n)!=0)throw 2;
#endif
        int error[Lanes]={};
        for_lanes([&](int lane){
            try {
                for(int j=n*lane/Lanes;j<n*(lane+1)/Lanes;j++){
                    const int off=3*offsets[j]+orderP[c];
                    int val=stats[lane].predict(*streams[lane],c,pass,f.data()+j*48,int(predictions[j]),
                                          IO::writing?int(src[off]):0,logits.data()+32*j);
                    if constexpr(!IO::writing)dst[off]=B(val);
                }
            }catch(...){error[lane]=1;}
        });
        for(int e:error)if(e)throw 1;
        progress.advance(n);
        n=0;
    }
};
}
extern "C" int fast_encode(int mode,int threads,int w,int h,const B* rgb,B** dest,size_t* size){
    if(!rgb||!dest||!size||!net.id||!valid(w,h)||threads!=8||mode!=0)return 1;
    try{
        auto work=std::make_unique<Work<Encoder>>(w,h,rgb,nullptr);
        for(auto& s:work->streams){
            s=std::make_unique<Encoder>();s->bytes.reserve(size_t(w)*h/Lanes+512);
        }
        passes(w,h,*work);size_t len=Front;
        for(auto& s:work->streams){s->finish();len+=s->bytes.size();}
        auto out=static_cast<B*>(malloc(len));if(!out)return 2;
        memcpy(out,"PYF1",4);put32(out+4,net.id);put32(out+8,w);put32(out+12,h);
        B* p=out+Front;
        for(int j=0;j<Lanes;j++){
            auto& bytes=work->streams[j]->bytes;
            put32(out+16+4*j,uint32_t(bytes.size()));
            memcpy(p,bytes.data(),bytes.size());p+=bytes.size();
        }
        *dest=out;*size=len;return 0;
    }catch(...){return 3;}
}
extern "C" int fast_decode(int threads,const B* src,size_t n,int w,int h,B* out){
    if(!src||!out||n<Front||threads!=8||!net.id||!valid(w,h)||memcmp(src,"PYF1",4)||
        get32(src+4)!=net.id||get32(src+8)!=U(w)||get32(src+12)!=U(h))return 1;
    try{
        auto work=std::make_unique<Work<Decoder>>(w,h,out,out);size_t pos=Front;
        for(int j=0;j<Lanes;j++){
            size_t count=get32(src+16+4*j);
            if(count<5||count>n-pos||src[pos]!=0)return 2;
            work->streams[j]=std::make_unique<Decoder>(src+pos,count);
            pos+=count;
        }
        if(pos!=n)return 2;
        passes(w,h,*work);
        for(auto& s:work->streams)if(s->p!=s->end||s->value)return 3;
        return 0;
    }catch(...){return 4;}
}
extern "C" void fast_free(B* b){free(b);}
