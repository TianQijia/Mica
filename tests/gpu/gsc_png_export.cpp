#include "../../src/engine/gpu/common/formats/png_export.hpp"
#include <cassert>
#include <iostream>

using namespace mica::gsc;
namespace writer=pngexport;
static U big(const Byte* p) { return U(p[0])<<24|U(p[1])<<16|U(p[2])<<8|p[3]; }

int main() {
    for(U c:{3u,4u}){
        U w=513,h=99;
        Bytes filtered((w*c+1)*h,0);
        for(U y=0;y<h;++y){
            filtered[y*(w*c+1)]=1;
            for(U x=0;x<w*c;++x)filtered[y*(w*c+1)+1+x]=Byte(x%c);
        }
        auto png=writer::compressed(w,h,c,filtered);
        assert(png.size()<filtered.size()/10);
        assert(!std::memcmp(png.data(),"\211PNG\r\n\032\n",8));
        assert(big(png.data()+16)==w && big(png.data()+20)==h && png[25]==(c==3?2:6));
        const U size=big(png.data()+33);
        assert(png.size()==57+size && !std::memcmp(png.data()+37,"IDAT",4));
        assert(big(png.data()+41+size)==crc32(0,png.data()+37,size+4));
        assert(!std::memcmp(png.data()+png.size()-8,"IEND",4));
        Bytes decoded(filtered.size());
        uLongf len=decoded.size();
        assert(uncompress(decoded.data(),&len,png.data()+41,size)==Z_OK);
        assert(len==filtered.size() && decoded==filtered);
        // Data with random-looking bytes must also round-trip even if zlib
        // chooses stored blocks for a particular incompressible segment.
        U state=123;
        for(auto& b:filtered){state=state*1664525u+1013904223u;b=Byte(state>>24);}
        png=writer::compressed(w,h,c,filtered);
        len=decoded.size();
        assert(uncompress(decoded.data(),&len,png.data()+41,big(png.data()+33))==Z_OK);
        assert(len==filtered.size() && decoded==filtered);
    }
    bool rejected=false;
    try { (void)writer::compressed(1,1,3,Bytes(1)); } catch(const Error&) { rejected=true; }
    assert(rejected);
    std::cout<<"Compressed PNG host writer: PASS\n";
}
