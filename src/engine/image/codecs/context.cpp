// Pixel-conditional neural entropy model. Each input is derived from earlier
// reconstructed pixels or completely decoded earlier colour planes.
#include "../../common/codec_progress.hpp"
#include "common/neural.hpp"
#include <type_traits>

using namespace shcodec;
using namespace shcodec::neural;
namespace {
Net net; // CXM uses separate weights from the two pyramid formats.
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

extern "C" int ctx_init(const B* src,size_t n){
    return loadModel(net,src,n);
}
extern "C" int ctx_encode(int mode,int threads,int w,int h,const B *rgb,B** dest,size_t* size){
    if(threads!=1||mode||!valid(w,h)||!net.id||!rgb||!dest||!size)return 1;
    try{
        Encoder io;
        io.bytes.reserve(size_t(w)*h+64);io.bytes.resize(16);
        memcpy(io.bytes.data(),"SHC1",4);
        put32(io.bytes.data()+4,net.id);put32(io.bytes.data()+8,w);put32(io.bytes.data()+12,h);
        Process<Encoder> fn{io,net};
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
        Process<Decoder> fn{io,net};
        loop<true>(w,h,nullptr,rgb,fn);
        return io.p==io.end&&io.value==0?0:3;
    }catch(...){return 2;}
}
extern "C" void ctx_free(B* p){free(p);}
