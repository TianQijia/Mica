// PYM1: multiscale, plane-ordered lossless coding. Pixels in a pass are
// conditionally independent, so identical inference works on CPU or GPU.
#define ctx_examples pyr_unused_examples
#define ctx_init pyr_private_init
#define ctx_encode pyr_unused_encode
#define ctx_decode pyr_unused_decode
#define ctx_free pyr_unused_free
#define ada_encode pyr_inline_ada_encode
#define ada_decode pyr_inline_ada_decode
#define ada_free pyr_inline_ada_free
#include "context.cpp"
#undef ctx_init
#undef ctx_free
#undef ctx_examples
#undef ctx_encode
#undef ctx_decode
#if defined(SH_METAL) || defined(SH_D3D11)
#include "../../gpu/common/gpu_model.hpp"
#endif
namespace {
constexpr int Cap=131072;
bool gpu=false;
struct Site{int pos;int8_t features[48];uint8_t pred;};
constexpr int orderP[]={1,0,2};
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
constexpr int axis[12][2]={{-1,0},{1,0},{0,-1},{0,1},{-1,2},{1,2},{-1,-2},{1,-2},{-2,1},{2,1},{-2,-1},{2,-1}};
constexpr int diagonal[12][2]={{-1,-1},{1,1},{1,-1},{-1,1},{-1,3},{1,3},{-1,-3},{1,-3},{-3,1},{3,1},{-3,-1},{3,-1}};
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
struct Gather{
    int w,h;const B* src;int8_t* dest;int stride,skip=0;
    void flush(){}
    inline void visit(int c,int x,int y,int step,int pass){
        if(skip){--skip;return;}
        skip=stride-1;
        auto p=describe(src,w,h,c,x,y,step,pass,dest);
        dest[48]=symbol(p,src[3*(y*w+x)+orderP[c]]);dest+=49;
    }
};
template<class IO>struct Tiles{
    int w,h;const B *src;B* dst;Process<IO> stream;
    std::vector<int8_t> features;
    std::vector<int16_t> logits;
    std::vector<int> positions;
    std::vector<B> predictions;
    shp::CodecWork progress{"PYM1",w,h};
    int n=0;
    Tiles(int width,int height,const B* input,B* output,IO& io):
     w(width),h(height),src(input),dst(output),stream{io},
     features(Cap*48),logits(Cap*32),positions(Cap),predictions(Cap){}
    inline void visit(int c,int x,int y,int step,int pass){
        predictions[n]=B(describe(src,w,h,c,x,y,step,pass,features.data()+n*48));
        positions[n++]=3*(y*w+x)+orderP[c];
        if(n==Cap)flush();
    }
    void flush(){
        if(!n)return;
#if defined(SH_METAL) || defined(SH_D3D11)
        if(gpu && shpyr::eval(features.data(),logits.data(),n))throw 2;
#endif
        for(int i=0;i<n;i++){
            U counts[29];
            if(gpu){
                const int16_t* logit=logits.data()+i*32;
                const int highest=*std::max_element(logit,logit+29);
                for(int j=0;j<29;j++)counts[j]=net.lookup[std::min(1024,highest-logit[j])];
            }else net.infer(features.data()+i*48,counts);
            int a=positions[i];
            int real=stream.from_counts(counts,predictions[i],IO::writing?src[a]:0);
            if constexpr(!IO::writing)dst[a]=B(real);
        }
        progress.advance(n);
        n=0;
    }
};
}
extern "C" void pyr_examples(int w,int h,const B* rgb,int8_t* dst,int step){
    Gather trainer{w,h,rgb,dst,step};
    passes(w,h,trainer);
}
extern "C" int pyr_init(const B* model,size_t n,int use_gpu){
    int err=pyr_private_init(model,n);
    if(err)return err;
    gpu=false;
    if(use_gpu){
#if defined(SH_METAL) || defined(SH_D3D11)
        if(shpyr::init(shpyr::Model(net))!=0)return 5;
        gpu=true;
#else
        return 6;
#endif
    }
    return 0;
}
extern "C" int pyr_encode(int mode,int threads,int w,int h,const B* rgb,B** dest,size_t* size){
    if(mode||threads!=1||!valid(w,h)||!net.id||!rgb||!dest||!size)return 1;
    try{
        Encoder io;io.bytes.reserve(size_t(w)*h+32);io.bytes.resize(16);
        memcpy(io.bytes.data(),"PYM1",4);put32(io.bytes.data()+4,net.id);put32(io.bytes.data()+8,w);put32(io.bytes.data()+12,h);
        Tiles<Encoder> tiles(w,h,rgb,nullptr,io);
        passes(w,h,tiles);io.finish();*size=io.bytes.size();*dest=(B*)malloc(*size);
        if(!*dest)return 3;
        memcpy(*dest,io.bytes.data(),*size);
        return 0;
    }catch(...){return 2;}
}
extern "C" int pyr_decode(int threads,const B* src,size_t size,int w,int h,B* rgb){
    if(threads!=1||!valid(w,h)||!net.id||!src||!rgb||size<21||memcmp(src,"PYM1",4)||
       get32(src+4)!=net.id||get32(src+8)!=U(w)||get32(src+12)!=U(h)||src[16]!=0)return 1;
    try{
        Decoder io(src+16,size-16);
        Tiles<Decoder> tiles(w,h,rgb,rgb,io);passes(w,h,tiles);
        return io.p==io.end&&io.value==0?0:3;
    }catch(...){return 2;}
}
extern "C" void pyr_free(B* data){free(data);}
#include "lanes.inl"
