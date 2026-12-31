#pragma once
// Integer neural inference and probability coding for SHC1, PYM1 and PYF1.
#include "range.hpp"
#include <cmath>

namespace shcodec::neural {
using U=uint32_t;using B=uint8_t;
inline constexpr int F=48;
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
};

inline int loadModel(Net& net,const B* src,size_t n){
    if(!src||n!=14858||memcmp(src,"CXM1",4))return 1;
    const B* p=src+8;net.id=0;
    try{
        net.a.read(p);net.b.read(p);net.c.read(p);
        for(auto& v:net.lookup){v=uint16_t(p[0]+p[1]*256);p+=2;if(!v||v>32768)return 2;}
        net.id=get32(src+4);return net.id?0:3;
    }catch(...){return 4;}
}

template<class IO>struct Process{
    IO& io;
    const Net& net;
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
} // namespace shcodec::neural
