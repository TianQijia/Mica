#include "readers.hpp"
#include <webp/decode.h>

namespace shp::input {
void readWebp(const Bytes& f,Raster& im) {
    require(f.size()>=20 && le(f.data()+4)==f.size()-8);
    WebPBitstreamFeatures info{};
    require(WebPGetFeatures(f.data(),f.size(),&info)==VP8_STATUS_OK);
    require(!info.has_animation,multi);
    int frames=0;
    for(size_t i=12;i<f.size();) {
        require(f.size()-i>=8);
        const B* q=f.data()+i;
        const size_t n=le(q+4);
        require(uint64_t(n)+(n&1)<=f.size()-i-8);
        require(!tag(q,"ANIM") && !tag(q,"ANMF"),multi);
        if(tag(q,"VP8 ") || tag(q,"VP8L")) ++frames;
        i+=8+n+(n&1);
    }
    require(frames==1,multi);
    im.allocate(info.width,info.height);
    require(WebPDecodeRGBAInto(f.data(),f.size(),im.rgba.data(),im.rgba.size(),int(im.w*4)));
}
} // namespace shp::input
