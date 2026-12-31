#pragma once
// Sparse ink prediction shared by DEN1, TUR1 and PRI1.
#include "adaptive_predictor.hpp"
#include <memory>

namespace shcodec {
struct InkPoint { int g=0, c[2]={}, error[2]={}; };
struct InkModel {
    Frequency support[1024];
    Frequency opacity[64][256];
    Distribution offset[2][10][10];
    // Per-channel and per-locality coverage ratios start neutral.
    int ratio[2]={1024,1024};
    Expert correction[2][12];
};

// The green distance to paper approximates coverage. Nearby nonwhite samples
// provide four estimates of the amount of each other pigment at that coverage.
template<class IO>
void ink(IO& io,int w,int h,const uint8_t* src,uint8_t* dst) {
    auto model=std::make_unique<InkModel>();
    auto& m=*model;
    std::vector<InkPoint> buf((w+4)*3);
    for(int y=0;y<h;++y) {
        InkPoint *row=buf.data()+(y%3)*(w+4)+2;
        InkPoint *above=buf.data()+((y+2)%3)*(w+4)+2;
        InkPoint *upper=buf.data()+((y+1)%3)*(w+4)+2;
        for(int x=0;x<w;++x) {
            const auto pos=(size_t(y)*w+x)*3;
            InkPoint& pt=row[x];
            const InkPoint* near[]={row+x-1,above+x,above+x-1,above+x+1,
                                     row+x-2,above+x-2,above+x+2,upper+x-1,upper+x,upper+x+1};
            int mask=0;
            for(int k=0;k<10;++k) mask|=(near[k]->g!=0)<<k;
            int value[3]={};
            if constexpr(IO::writing)
                for(int k=0;k<3;k++) value[k]=255-src[pos+k];
            bool marked=io.bit(m.support[mask],(value[0]|value[1]|value[2])!=0);
            pt=InkPoint();
            if(!marked) {
                if constexpr(!IO::writing) std::memset(dst+pos,255,3);
                continue;
            }
            const int w0=near[0]->g,n=near[1]->g,nw=near[2]->g;
            const int med=std::clamp(w0+n-nw,std::min(w0,n),std::max(w0,n));
            auto* tree=m.opacity[(med>>4)+16*((w0!=0)+2*(n!=0))];
            int node=1;
            for(int b=7;b>=0;--b) node=node*2+io.bit(tree[node],(value[1]>>b)&1);
            pt.g=value[1]=node-256;
            for(int c=0;c<2;++c) {
                const int channel=c*2;
                const int base=(m.ratio[c]*pt.g+512)>>10;
                int f[16]={},maxg=0,activity=0,sx=0,sy=0;
                for(int k=0;k<6;++k) {
                    const InkPoint& s=*near[k];
                    maxg=std::max(maxg,s.g);
                    if(s.g) {
                        const int wt=k<2 ? 4 : k<4 ? 2 : 1;
                        sx+=wt*s.g*s.g;
                        sy+=wt*s.c[c]*s.g;
                        const int delta=s.c[c]*1024-m.ratio[c]*s.g;
                        f[k]=std::clamp((delta*pt.g)/(1024*std::max(s.g,16)),-40,40);
                        f[k+6]=s.error[c];
                    }
                    activity+=std::abs(s.error[c]);
                }
                f[12]=pt.g/16;
                f[13]=c?pt.error[0]:0;
                f[14]=c?pt.c[0]-pt.g:0;
                f[15]=1;
                Expert& e=m.correction[c][(maxg>0)+(maxg>50)+3*(pt.g>64)+6*(pt.g>128)];
                // Local weighted least squares, regularized by the
                // per-channel online estimate when coverage is very low.
                const int loc=(sy*pt.g+512*base+(sx+512)/2)/(sx+512);
                const int pred=e.infer(loc,f);
                const int p=std::clamp((pred+512)/1024,0,255);
                auto& dist=m.offset[c][bucket(pt.g)/2][bucket(activity)/3];
                const int delta=value[channel]-p;
                const unsigned rank=2*std::abs(delta)-(delta<0);
                const unsigned low=dist.code(io,std::min(rank,255u));
                int z=int(low);
                if(low==255) z+=int(dist.code(io,rank-255));
                const int real=p+((z&1)?-(z+1)/2:z/2);
                if(unsigned(real)>255) throw 1;
                value[channel]=pt.c[c]=real;
                pt.error[c]=real-p;
                e.learn(real*1024-pred,f);
                if(pt.g>12) m.ratio[c]=std::clamp(m.ratio[c]+(real*1024/pt.g-m.ratio[c])/24,0,2048);
            }
            if constexpr(!IO::writing)
                for(int k=0;k<3;k++) dst[pos+k]=uint8_t(255-value[k]);
        }
    }
}
} // namespace shcodec
