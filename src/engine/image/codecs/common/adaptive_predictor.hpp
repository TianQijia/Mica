#pragma once
// The ADA2 prediction model is also used for dense DEN1 bands.
#include "range.hpp"

namespace shcodec {
struct Pixel {
    int16_t sample[3]={}, error[3]={};
};
struct Expert {
    static constexpr int K=16, scale=1024;
    int16_t weight[K]={};
    inline int infer(int base, const int* f) const {
        int y=base*scale;
        for (int j=0;j<K;++j) y+=weight[j]*f[j];
        return y;
    }
    // Normalized online gradient descent. Bound the influence of a single outlier.
    inline void learn(int error,const int* f) {
        int norm=64;
        for(int j=0;j<K;++j) norm+=f[j]*f[j];
        const int step=std::clamp(error,-24*scale,24*scale)*96/norm;
        for (int j=0;j<K;++j)
            weight[j]=int16_t(std::clamp(weight[j]+step*f[j]/1024,-1536,1536));
    }
};
struct Channel {
    Expert models[8][48];
    Distribution probs[5][6][32];
    Frequency sign[9][11][8][4];
};

template<class IO>
void run(IO& io, int width,int height,const uint8_t* src,uint8_t* dst) {
    std::vector<Channel> model(3);
    const int stride=width+4;
    std::vector<Pixel> mem(size_t(stride)*3);
    const int order[3]={1,0,2};
    for (int y=0;y<height;++y) {
        Pixel* line=mem.data()+(y%3)*stride+2;
        Pixel* prev=mem.data()+((y+2)%3)*stride+2;
        Pixel* prev2=mem.data()+((y+1)%3)*stride+2;
        for(int x=0;x<width;++x) {
            Pixel& now=line[x];
            const Pixel &w=line[x-1], &n=prev[x], &nw=prev[x-1], &ne=prev[x+1];
            const size_t pos=(size_t(y)*width+x)*3;
            for(int c=0;c<3;++c) {
                // The first plane is green. The next planes store R-G and B-G.
                const int bias=c ? now.sample[0] : 0;
                const int l=w.sample[c], t=n.sample[c], d=nw.sample[c], r=ne.sample[c];
                const int med=std::clamp(l+t-d,std::min(l,t),std::max(l,t));
                const int ax=std::abs(t-d)+std::abs(l-line[x-2].sample[c]);
                const int ay=std::abs(l-d)+std::abs(t-prev2[x].sample[c]);
                const int rough=ax+ay;
                const int shape=ax>2*ay ? 0 : ay>2*ax ? 1 : ((l-d)*(t-d)>0 ? 2 : 3);
                const int el=w.error[c], et=n.error[c], eg=c ? now.error[0] : 0;
                const int a1=l-line[x-2].sample[c], a2=t-prev2[x].sample[c];
                const int a3=t-prev2[x-1].sample[c], a4=t-prev2[x+1].sample[c];
                // The learner sees only decoded samples and past errors.
                const int features[16]={
                    l-med,t-med,r-med,a1,a2,el+et,eg,c==2?now.error[1]:r-t,
                    d-med,el-et,nw.error[c],ne.error[c],a3,a4,
                    prev[x-2].sample[c]-d,prev[x+2].sample[c]-r
                };
                // Pick a local expert before observing this symbol.
                const int texture=rough>100?3:rough>40?2:rough>8?1:0;
                const int cross0=std::abs(eg), colorclass=cross0>6;
                const int clip=(med+bias>=250 || med+bias<=5);
                const int mid=(l==med?1:t==med?2:0);
                const int group=texture+4*(mid+3*colorclass+6*clip);
                Expert& expert=model[c].models[shape+(rough>24 ? 4 : 0)][group];
                const int pred=expert.infer(med+bias,features);
                const int p=std::clamp((pred+512)/1024,0,255);
                const int activity=(std::abs(el)+std::abs(et))*4+
                    2*(std::abs(nw.error[c])+std::abs(ne.error[c]))+rough;
                const int level=cross0==0 ? 0 : cross0<3 ? 1 : cross0<8 ? 2 : cross0<24 ? 3 : 4;
                const int boundary=(p==255 || p==0) ? 1 : (std::abs(l-t)+std::abs(d-t)==0) ? 2 : 0;
                const int frac=pred-p*1024;
                const int bits=bucket(activity);
                const int nearest=std::min(p,255-p);
                const int ctx=boundary+3*(std::abs(frac)>200 && bits<10);
                auto& dist=model[c].probs[level][ctx][bits];
                int real=0;
                if constexpr(IO::writing) real=src[pos+order[c]];
                const unsigned mag=dist.code(io, unsigned(std::abs(real-p)));
                if(!mag) real=p;
                // Beyond the nearer endpoint there is only one legal sign.
                else if (mag>unsigned(nearest)) {
                    real=p<128?p+int(mag):p-int(mag);
                    if(unsigned(real)>255u) throw 1;
                } else {
                    // Residual polarity often follows either the green-channel error or
                    // the direction of the learned correction at small magnitudes.
                    const int sc=(eg>0 ? 1 : eg<0 ? 2 : 0)+3*(med+bias>p ? 1 : med+bias<p ? 2 : 0);
                    auto& sign=model[c].sign[sc][bits/3][(frac+512)>>7][std::min(4u,mag)-1];
                    real=p+(io.bit(sign,real<p)?-int(mag):int(mag));
                }
                if constexpr(!IO::writing) dst[pos+order[c]]=uint8_t(real);
                now.sample[c]=int16_t(real-bias);
                now.error[c]=int16_t(real-p);
                expert.learn(real*1024-pred,features);
            }
        }
    }
}
} // namespace shcodec
