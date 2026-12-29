#ifndef LAT_SIGNATURE
#define LAT_SIGNATURE "LAT1"
#define LAT_BASE "FIT1"
#endif
// LAT1: reversible proxy plus an exact correction stream. Only the uncompressed
// RGB buffer is visible to the detector and to the encoder. No file metadata.
#include <algorithm>
#include <cstdint>
#include "../../image_limits.hpp"
#include <cstdlib>
#include <cstring>
#include <vector>
#include <memory>
#include <turbojpeg.h>
#include <zlib.h>
extern "C" int fit_encode(int,int,int,int,const uint8_t*,uint8_t**,size_t*);
extern "C" int fit_decode_untagged(int,const uint8_t*,size_t,int,int,uint8_t*);
extern "C" void fit_free(uint8_t*);
namespace {
using B=uint8_t;
using Bytes=std::vector<B>;
void put(B* p,unsigned v){for(int j=0;j<4;++j)p[j]=B(v>>(8*j));}
unsigned get(const B* p){return unsigned(p[0])|(unsigned(p[1])<<8)|(unsigned(p[2])<<16)|(unsigned(p[3])<<24);}
bool valid(int w,int h){return w>0&&h>0&&shlimit::dimensions(w,h);}
using Handle=std::unique_ptr<void,decltype(&tjDestroy)>;
// Test membership of the integer YCbCr reconstruction lattice, skipping
// near-gray colors, which often round-trip even for never-compressed inputs.
bool probe(const B* src,int w,int h){
    if(w<96||h<96)return false;
    size_t count=0,err=0,n=size_t(w)*h;
    for(size_t i=0;i<n;i+=n/3000+1){
        const int r=src[3*i],g=src[3*i+1],b=src[3*i+2];
        if(std::abs(r-g)+std::abs(g-b)<5)continue;
        const int y=(19595*r+38470*g+7471*b+32768)>>16;
        const int cb=(-11059*r-21709*g+32768*b+32768)>>16;
        const int cr=(32768*r-27439*g-5329*b+32768)>>16;
        ++count;
        err+=(r!=y+((91881*cr+32768)>>16)||g!=y+((-22554*cb-46802*cr+32768)>>16)||b!=y+((116130*cb+32768)>>16));
    }
    return count>=64 && err*10<count;
}
bool proxy(tjhandle enc,tjhandle dec,const B* src,int pitch,int w,int h,int q,Bytes& stream,Bytes& pixels){
    const unsigned long bound=tjBufSize(w,h,TJSAMP_444);
    if(bound==static_cast<unsigned long>(-1))return false;
    stream.resize(bound);B* p=stream.data();unsigned long n=bound;
    if(tjCompress2(enc,src,w,pitch,h,TJPF_RGB,&p,&n,TJSAMP_444,q,TJFLAG_ACCURATEDCT|TJFLAG_NOREALLOC))return false;
    stream.resize(n);pixels.resize(size_t(w)*h*3);
    return !tjDecompress2(dec,p,n,pixels.data(),w,0,h,TJPF_RGB,TJFLAG_ACCURATEDCT|TJFLAG_STOPONWARNING);
}
bool trial(const B* rgb,int w,int h,Bytes& out){
    Handle enc(tjInitCompress(),tjDestroy),dec(tjInitDecompress(),tjDestroy);
    if(!enc||!dec)return false;
    // Select a quantizer by comparing two spatially separate patches. Avoid
    // guessing from the input file extension or assuming an export quality.
    Bytes jpeg,pix;
    constexpr int side=48;
    int best=-1,bestError=1<<30;
    for(int q=50;q<=99;++q) {
        int error=0;
        for(int k:{1,3}) {
            int x=(((w-side)*k/4)/8)*8,y=(((h-side)*k/4)/8)*8;
            const auto *patch=rgb+3*(w*y+x);
            if(!proxy(enc.get(),dec.get(),patch,3*w,side,side,q,jpeg,pix))return false;
            for(int j=0;j<side;j++)for(int i=0;i<3*side;i++)
                error+=std::min(8,std::abs(patch[3*w*j+i]-pix[3*side*j+i]));
        }
        if(error<bestError){bestError=error;best=q;}
    }
    if(bestError>side*side*6||!proxy(enc.get(),dec.get(),rgb,3*w,w,h,best,jpeg,pix))return false;
    const size_t N=size_t(w)*h;
    Bytes diff(3*N);
    // Store every correction modulo 256. A reversible color lift keeps
    // equal RGB corrections together, leaving long zero runs for DEFLATE.
    for(size_t i=0;i<N;i++){
        int dg=rgb[3*i+1]-pix[3*i+1];
        diff[i]=B(dg);diff[N+i]=B(rgb[3*i]-pix[3*i]-dg);diff[2*N+i]=B(rgb[3*i+2]-pix[3*i+2]-dg);
    }
    uLongf len=compressBound(diff.size());
    const size_t off=20+jpeg.size();
    out.resize(off+len);
    if(compress2(out.data()+off,&len,diff.data(),diff.size(),1)!=Z_OK)return false;
    out.resize(off+len);auto* p=out.data();std::memcpy(p,LAT_SIGNATURE,4);put(p+4,1);put(p+8,w);put(p+12,h);
    put(p+16,jpeg.size());std::memcpy(p+20,jpeg.data(),jpeg.size());
    return true;
}
}
extern "C" int lat_encode(int mode,int threads,int w,int h,const B* rgb,B** out,size_t* n){
    if(!out||!n||!valid(w,h)||!rgb||mode||threads<1||threads>8)return 1;
    *out=nullptr;*n=0;
    try{
        B* ptr=nullptr;size_t size=0;
        if(fit_encode(0,threads,w,h,rgb,&ptr,&size))return 2;
        std::unique_ptr<B,decltype(&fit_free)> base(ptr,fit_free);
        Bytes candidate;
        if(probe(rgb,w,h)&&trial(rgb,w,h,candidate)&&candidate.size()<size){
            std::memcpy(ptr,candidate.data(),candidate.size());size=candidate.size();
        }else std::memcpy(ptr,LAT_SIGNATURE,4);
        *out=base.release();*n=size;
        return 0;
    }catch(...){return 2;}
}
extern "C" int lat_decode(int threads,const B* data,size_t n,int w,int h,B* rgb){
    if(!data||!rgb||!valid(w,h)||n<=20||threads<1||threads>8||std::memcmp(data,LAT_SIGNATURE,4)||
        get(data+8)!=unsigned(w)||get(data+12)!=unsigned(h))return 1;
    try{
        if(get(data+4)==0)
            return fit_decode_untagged(threads,data,n,w,h,rgb);
        size_t bytes=get(data+16);
        if(get(data+4)!=1||bytes<4||bytes>=n-20)return 1;
        Handle dec(tjInitDecompress(),tjDestroy);
        int a,b,ss,space;
        if(!dec||tjDecompressHeader3(dec.get(),data+20,bytes,&a,&b,&ss,&space)||a!=w||b!=h||
           ss!=TJSAMP_444||space!=TJCS_YCbCr)return 2;
        if(tjDecompress2(dec.get(),data+20,bytes,rgb,w,0,h,TJPF_RGB,TJFLAG_ACCURATEDCT|TJFLAG_STOPONWARNING))return 2;
        const size_t N=size_t(w)*h;
        uLongf len=3*N; uLong left=n-20-bytes;
        Bytes diff(len);
        if(uncompress2(diff.data(),&len,data+20+bytes,&left)!=Z_OK||len!=3*N||left!=n-20-bytes)return 3;
        for(size_t i=0;i<N;i++){
            rgb[3*i+1]+=diff[i];rgb[3*i]+=diff[i]+diff[N+i];rgb[3*i+2]+=diff[i]+diff[2*N+i];
        }
        return 0;
    }catch(...){return 2;}
}
extern "C" void lat_free(B* p){fit_free(p);}
