#include "../../src/engine/gpu/common/formats/bmp_layout.hpp"
#include "../../src/engine/gpu/common/formats/gsc_source_layout.hpp"
#include <cassert>
using namespace mica::gsc;
static void set(Bytes& b,size_t at,U v) {
    for(unsigned i=0;i<4;++i)b[at+i]=Byte(v>>(i*8));
}
static Bytes make(U w,int h,U bpp) {
    U absH=h<0?U(-h):U(h),stride=(w*(bpp/8)+3)&~U(3);
    Bytes b(61+stride*absH+7,0x9d);
    std::fill(b.begin(),b.begin()+54,Byte(0));
    b[0]='B';b[1]='M';set(b,2,U(b.size()-7));set(b,10,61);set(b,14,40);
    set(b,18,w);set(b,22,U(h));b[26]=1;b[28]=Byte(bpp);
    return b;
}
static bool reject(Bytes b){try{(void)bmp::Layout::read(b.data(),b.size());return false;}catch(...){return true;}}
int main(){
    for(U bpp:{24u,32u})for(int h:{-3,3})for(U w:{1u,3u,17u}){
        auto b=make(w,h,bpp);const auto saved=b;
        auto x=bmp::Layout::read(b.data(),b.size());
        auto preview=bmp::Layout::readHeader(b.data(),54,b.size());
        assert(preview.offset==x.offset&&preview.raster==x.raster);
        bool shortPreview=false;
        try{(void)bmp::Layout::readHeader(b.data(),53,b.size());}catch(const Error&){shortPreview=true;}
        assert(shortPreview);
        assert(x.width==w&&x.height==3&&x.topDown==(h<0)&&x.channels==bpp/8);
        assert(x.offset==61&&x.raster==x.stride*3&&x.stride==((w*x.channels+3u)&~3u));
        Bytes r(b.begin(),b.begin()+x.offset);
        r.insert(r.end(),b.begin()+x.offset,b.begin()+x.offset+x.raster);
        r.insert(r.end(),b.begin()+x.offset+x.raster,b.end());
        assert(r==saved);
        source::Header head;head.sourceMarker=source::bmpMarker;head.original=head.payload=U(b.size());
        head.width=x.width;head.height=x.height;head.rows=x.raster;
        head.format=x.channels|(x.topDown?256u:0u);
        auto packet=head.write(b);
        auto got=source::Header::read(packet.data(),source::headerBytes,packet.size());
        assert(got.sourceMarker==source::bmpMarker&&got.rows==x.raster);
        packet[32] ^= 1;
        bool failed=false;
        try{(void)source::Header::read(packet.data(),packet.size(),packet.size());}catch(const Error&){failed=true;}
        assert(failed);
        auto bad=b;set(bad,10,53);assert(reject(bad));
        bad=b;set(bad,2,U(b.size()+1));assert(reject(bad));
        bad=b;set(bad,22,0x80000000u);assert(reject(bad));
        bad=b;set(bad,30,3);assert(reject(bad));
        bad=b;set(bad,34,x.raster-1);assert(reject(bad));
        bad=b;bad.resize(x.offset+x.raster-1);assert(reject(bad));
    }
}
