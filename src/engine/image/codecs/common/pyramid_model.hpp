#pragma once
// PYM1 and PYF1 share the model loaded by pyr_init and the spatial pass order.
#include "neural.hpp"
#include "../../../common/codec_progress.hpp"
#if defined(SH_METAL) || defined(SH_D3D11)
#include "../../../gpu/common/gpu_model.hpp"
#endif

namespace shcodec::pyramid {
using neural::B;
using neural::slog;
extern neural::Net net;
extern bool gpu;
inline constexpr int Cap=131072;
inline constexpr int orderP[]={1,0,2};
// Level 0 is a coarse lattice, then alternate square centres and edge midpoints.
template<class F>void passes(int w,int h,F&& fn){
    for(int c=0;c<3;c++){
        for(int pass=0;pass<7;pass++){
            const int step=pass==0?8:4>>((pass-1)/2);
            const int stride=pass==0?8:step*2;
            int startY=(pass&1)?step:0;
            for(int y=startY;y<h;y+=pass&&!(pass&1)?step:stride){
                const int startX=pass==0?0:((pass&1)||!(y&step)?step:0);
                for(int x=startX;x<w;x+=stride)fn.visit(c,x,y,step,pass);
            }
            fn.flush();
        }
    }
}
inline constexpr int axis[12][2]={{-1,0},{1,0},{0,-1},{0,1},{-1,2},{1,2},{-1,-2},{1,-2},{-2,1},{2,1},{-2,-1},{2,-1}};
inline constexpr int diagonal[12][2]={{-1,-1},{1,1},{1,-1},{-1,1},{-1,3},{1,3},{-1,-3},{1,-3},{-3,1},{3,1},{-3,-1},{3,-1}};
inline int describe(const B* pix,int w,int h,int c,int x,int y,int step,int pass,int8_t* f){
    const B* here=pix+3*(y*w+x);
    int g=c?here[1]:0,rg=c==2?here[0]-g:0;
    int v[12],median=c?0:160;
    f[0]=c==0?64:0;f[1]=c==1?64:0;f[2]=c==2?64:0;
    f[8]=slog(g);f[9]=slog(rg);f[10]=int8_t(pass==0?100:(pass&1)?-64:0);f[11]=step*12;
    const auto& dirs=(pass&1)?diagonal:axis;
    int n=0,sum=0;
    for(int i=0;i<12;i++){
        const int xx=x+dirs[i][0]*step,yy=y+dirs[i][1]*step;
        if(pass&&unsigned(xx)<unsigned(w)&&unsigned(yy)<unsigned(h)){
            const B* near=pix+(yy*w+xx)*3;
            int gg=c?near[1]:0;
            v[i]=near[orderP[c]]-gg;
            if(i<4){sum+=v[i];n++;}
            f[24+i]=slog(gg-g);
            f[36+i]=c==2?slog(near[0]-gg-rg):0;
        }else{
            f[24+i]=0;f[36+i]=0;v[i]=-999;
        }
    }
    if(n)median=(sum+(sum>=0 ? n/2 : -n/2))/n;
    for(int i=0;i<12;i++){
        if(v[i]==-999)v[i]=median;
    }
    if(n==4) {
        // Edge-directed interpolation with bounded integer weights.
        int d0=std::abs(v[0]-v[1])+3,d1=std::abs(v[2]-v[3])+3;
        int t=(v[0]+v[1])*d1+(v[2]+v[3])*d0;
        median=(t+(t>=0?1:-1)*(d0+d1))/(2*(d0+d1));
    }
    const int p=std::clamp(median+g,0,255);
    f[3]=p/2-64;f[4]=slog(255-p);f[5]=slog(p);
    f[6]=slog(median);f[7]=slog(median+g-p);
    for(int i=0;i<12;i++)f[12+i]=slog(v[i]-median);
    return p;
}
} // namespace shcodec::pyramid
