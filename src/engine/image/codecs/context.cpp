// Pixel-conditional neural entropy model. Each input is derived from earlier
// reconstructed pixels or completely decoded earlier colour planes.
#include "../../common/codec_progress.hpp"
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <algorithm>
#include <vector>
#include <array>
#include <cmath>
#include <type_traits>
namespace {
using U=uint32_t;using B=uint8_t;
constexpr int F=48;
inline int slog(int x) {
    if(!x)return 0;
    unsigned a=unsigned(std::abs(x)),k=31-__builtin_clz(a);
    int v=std::min(127,int(12*(k+1)+((a-(1u<<k))*12>>k)));
    return x<0?-v:v;
}
inline int group(int d){
    int n=std::abs(d);
    if(!n)return 0;
    int m=n<=8?n:6+(31-__builtin_clz(n-1));
    return 2*m-(d<0);
}
inline int symbol(int p,int x){
    if(x==255)return 27;
    if(x==0)return 28;
    return group(x-p);
}
inline int nbits(int sym){return sym>16&&sym<27?((sym+1)>>1)-6:0;}
struct Cell{int16_t v=0,e=0;};
struct Census;
template<bool Dec,class Fn>
void loop(int w,int h,const B* src,B* out,Fn& fn){
    int stride=w+4;
    std::vector<Cell> line(stride*3);
    shp::CodecWork rows("CXM",w,h);
    const int order[]={1,0,2};
    const B* source=Dec ? out:src;
    for(int c=0;c<3;c++){
        std::fill(line.begin(),line.end(),Cell{});
        for(int y=0;y<h;y++){
            Cell *l0=line.data()+stride*(y%3)+2,*l1=line.data()+stride*((y+2)%3)+2,*l2=line.data()+stride*((y+1)%3)+2;
            for(int x=0;x<w;x++){
                size_t idx=(size_t(y)*w+x)*3;
                int ch=order[c],g=c?source[idx+1]:0,rg=c==2?source[idx]-g:0;
                int a=l0[x-1].v,b=l1[x].v,d=l1[x-1].v,r=l1[x+1].v;
                int med=std::clamp(a+b-d,std::min(a,b),std::max(a,b));
                int p=std::clamp(g+med,0,255);
                int value=Dec?0:src[idx+ch];
                if(fn.need()){
                    const Cell near[]={l0[x-1],l1[x],l1[x-1],l1[x+1],l0[x-2],l2[x],l1[x-2],l1[x+2],l2[x-1],l2[x+1],l2[x-2],l2[x+2]};
                    alignas(16) int8_t f[F]={};
                    f[c]=64;
                    f[3]=p/2-64;
                    f[4]=slog(255-p);f[5]=slog(p);
                    f[6]=slog(med);f[7]=slog(g+med-p);
                    f[8]=slog(g);f[9]=slog(rg);
                    f[10]=slog(d+r-b*2);f[11]=slog(a+b-d-med);
                    for(int j=0;j<12;j++){
                        f[12+j]=slog(near[j].v-med);
                        if(j<8)f[24+j]=slog(near[j].e);
                    }
                    if(c){
                        int i=0;
                        for(int dy=-1;dy<=1;dy++)for(int dx=-1;dx<=1;dx++){
                            if(dx==0&&dy==0)continue;
                            if(unsigned(y+dy)<unsigned(h)&&unsigned(x+dx)<unsigned(w)){
                                const B* q=source+((y+dy)*size_t(w)+x+dx)*3;
                                f[32+i]=slog(q[1]-g);
                                if(c==2)f[40+i]=slog(q[0]-q[1]-rg);
                            }
                            i++;
                        }
                    }
                    value=fn.observe(f,p,value);
                }
                if(Dec)out[idx+ch]=B(value);
                l0[x]={int16_t(value-g),int16_t(value-p)};
            }
            if constexpr(!std::is_same_v<Fn,Census>)rows.advance(w);
        }
    }
}
struct Census{
    int8_t* dst;unsigned step,left;
    bool need(){if(left){--left;return false;}left=step-1;return true;}
    int observe(const int8_t* f,int p,int value){
        memcpy(dst,f,F);dst[F]=symbol(p,value);dst+=F+1;return value;
    }
};
}
extern "C" void ctx_examples(int w,int h,const B* src,int8_t* dst,int step){
    Census census{dst,unsigned(step),0};
    loop<false>(w,h,src,nullptr,census);
}

#ifndef ada_encode
#define ada_encode context_internal_ada_encode
#endif
#ifndef ada_decode
#define ada_decode context_internal_ada_decode
#endif
#ifndef ada_free
#define ada_free context_internal_ada_free
#endif
#include "adaptive.cpp"
#undef ada_encode
#undef ada_decode
#undef ada_free

namespace {
template<int N>struct Layer{
    alignas(64) int16_t weights[48][N];
    int32_t bias[N];
    void read(const B*& p) {
        for(auto& row:weights)for(auto& v:row){v=int16_t(p[0]+p[1]*256);p+=2;if(v< -10000||v>10000)throw 1;}
        for(auto& v:bias){v=int32_t(get32(p));p+=4;if(v< -16000000||v>16000000)throw 1;}
    }
    template<class T> inline void eval(const T* in,int16_t* out,int shift,bool relu) const{
        alignas(64) int32_t sums[N];
        memcpy(sums,bias,N*sizeof(int32_t));
        for(int j=0;j<48;j++){
            int16_t v=int16_t(in[j]);
            for(int i=0;i<N;i++)sums[i]+=weights[j][i]*v;
        }
        for(int i=0;i<N;i++){
            int a=(sums[i]+(1<<(shift-1)))>>shift;
            out[i]=int16_t(std::clamp(a,relu?0:-16000,relu?4096:16000));
        }
    }
};
struct Net{
    Layer<48> a,b; Layer<32> c;
    uint16_t lookup[1025];
    U id=0;
    inline void infer(const int8_t* features,U* counts) const{
        alignas(64) int16_t first[48],second[48],logit[32];
        a.eval(features,first,9,true);b.eval(first,second,10,true);c.eval(second,logit,11,false);
        int high=*std::max_element(logit,logit+29);
        for(int i=0;i<29;i++)counts[i]=lookup[std::min(1024,high-logit[i])];
    }
} net;
template<class IO>struct Process{
    IO& io;
    inline bool need(){return true;}
    inline void set(U start,U freq,U unit){
        if constexpr(IO::writing)io.low+=start*unit;
        else io.value-=start*unit;
        io.range=unit*freq;
        while(io.range<renorm){
            io.range<<=8;
            if constexpr(IO::writing)io.shift();
            else{
                if(io.p==io.end)throw 1;
                io.value=(io.value<<8)|*io.p++;
            }
        }
    }
    inline int observe(const int8_t* f,int p,int value){
        U counts[29];net.infer(f,counts);
        return from_counts(counts,p,value);
    }
    inline int from_counts(const U (&counts)[29],int p,int value){
        U total=0;for(auto v:counts)total+=v;
        U unit=io.range/total,start=0;
        int sym=0;
        if constexpr(IO::writing){
            sym=symbol(p,value);
            for(int i=0;i<sym;i++)start+=counts[i];
        }else{
            const U target=io.value/unit;
            if(target>=total)throw 1;
            while(start+counts[sym]<=target){start+=counts[sym];++sym;}
        }
        set(start,counts[sym],unit);
        if(sym>=27)return sym==27?255:0;
        if(sym==0)return p;
        const int bits=nbits(sym);
        int mag=(sym+1)>>1;
        if(bits){
            mag=1+(1<<bits);
            unit=io.range>>bits;
            int offset;
            if constexpr(IO::writing)offset=std::abs(value-p)-mag;
            else offset=int(io.value/unit);
            if(unsigned(offset)>=(1u<<bits))throw 1;
            set(U(offset),1,unit);
            mag+=offset;
        }
        const int x=p+((sym&1)?-mag:mag);
        if(unsigned(x)>255u)throw 1;
        return x;
    }
};
}
extern "C" int ctx_init(const B* src,size_t n){
    if(!src||n!=14858||memcmp(src,"CXM1",4))return 1;
    const B* p=src+8;net.id=0;
    try{
        net.a.read(p);net.b.read(p);net.c.read(p);
        for(auto& v:net.lookup){v=uint16_t(p[0]+p[1]*256);p+=2;if(!v||v>32768)return 2;}
        net.id=get32(src+4);return net.id?0:3;
    }catch(...){return 4;}
}
extern "C" int ctx_encode(int mode,int threads,int w,int h,const B *rgb,B** dest,size_t* size){
    if(threads!=1||mode||!valid(w,h)||!net.id||!rgb||!dest||!size)return 1;
    try{
        Encoder io;
        io.bytes.reserve(size_t(w)*h+64);io.bytes.resize(16);
        memcpy(io.bytes.data(),"SHC1",4);
        put32(io.bytes.data()+4,net.id);put32(io.bytes.data()+8,w);put32(io.bytes.data()+12,h);
        Process<Encoder> fn{io};
        loop<false>(w,h,rgb,nullptr,fn);
        io.finish();*size=io.bytes.size();*dest=(B*)malloc(*size);
        if(!*dest)return 3;
        memcpy(*dest,io.bytes.data(),*size);return 0;
    }catch(...){return 2;}
}
extern "C" int ctx_decode(int threads,const B* src,size_t size,int w,int h,B* rgb){
    if(threads!=1||!valid(w,h)||!net.id||!src||!rgb||size<21||memcmp(src,"SHC1",4)||
       get32(src+4)!=net.id||get32(src+8)!=U(w)||get32(src+12)!=U(h)||src[16]!=0)return 1;
    try{
        Decoder io(src+16,size-16);
        Process<Decoder> fn{io};
        loop<true>(w,h,nullptr,rgb,fn);
        return io.p==io.end&&io.value==0?0:3;
    }catch(...){return 2;}
}
extern "C" void ctx_free(B* p){free(p);}
