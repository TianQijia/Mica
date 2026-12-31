#include "readers.hpp"

namespace shp::input {
// Some decoders return the local frame, others the logical canvas. Accept
// only frames that cover the whole canvas and recover transparent RGB from
// the palette when a system decoder substitutes black.
void checkGifFrame(const Bytes& f,Raster& im) {
    require(f.size()>=13);
    const auto screen=le(f.data()+6);
    require(screen==(im.w | (im.h<<16)),"GIF 局部帧需保留原件");
    const B* palette=nullptr;
    size_t colors=0,pos=13;
    auto readTable=[&](unsigned flags){
        if(!(flags&128)) return;
        colors=size_t(2)<<(flags&7);
        require(f.size()-pos>=3*colors);
        palette=f.data()+pos;
        pos+=3*colors;
    };
    readTable(f[10]);
    unsigned index=256;
    while(pos<f.size() && f[pos]==0x21) {
        require(f.size()-pos>=3);
        const auto kind=f[pos+1];
        pos+=2;
        if(kind==0xf9) {
            require(f.size()-pos>=6 && f[pos]==4);
            index=f[pos+1]&1 ? f[pos+4] : 256;
        }
        while(pos<f.size() && f[pos]) {
            size_t n=f[pos++];
            require(n<=f.size()-pos);
            pos+=n;
        }
        require(pos<f.size());
        ++pos;
    }
    require(f.size()-pos>=10 && f[pos]==0x2c);
    const B* desc=f.data()+pos;
    require(le(desc+1)==0 && le(desc+5)==screen,"GIF 局部帧需保留原件");
    pos+=10;
    readTable(desc[9]);
    for(size_t i=0;i<im.rgba.size();i+=4){
        if(im.rgba[i+3])continue;
        require(palette && index<colors);
        std::memcpy(im.rgba.data()+i,palette+index*3,3);
    }
}
} // namespace shp::input
