// PYM1: multiscale, plane-ordered lossless coding. Pixels in a pass are
// conditionally independent, so identical inference works on CPU or GPU.
#include "common/pyramid_model.hpp"

using namespace shcodec;
using namespace shcodec::neural;
using namespace shcodec::pyramid;
namespace shcodec::pyramid {
neural::Net net;
bool gpu=false;
}

namespace {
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
     w(width),h(height),src(input),dst(output),stream{io,net},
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
    int err=loadModel(net,model,n);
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
