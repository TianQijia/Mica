#include "readers.hpp"
#include <turbojpeg.h>
#include <algorithm>
#include <memory>

namespace shp::input {
void readJpeg(const Bytes& f,Raster& im) {
    // Reject multi-picture / gain-map JPEG and appended images. A stuffed FF00
    // in entropy data is not a marker. APP1 stays in the original container.
    size_t i=2;
    bool end=false;
    while(i<f.size()) {
        while(i<f.size() && f[i]!=255) ++i;
        while(i<f.size() && f[i]==255) ++i;
        require(i<f.size());
        const B marker=f[i++];
        if(marker==0xd9) {end=true;break;}
        require(marker!=0xd8,multi);
        if(marker==0 || marker==1 || (marker>=0xd0 && marker<=0xd7)) continue;
        require(f.size()-i>=2);
        const size_t n=(f[i]<<8)+f[i+1];
        require(n>=2 && n<=f.size()-i);
        const B* q=f.data()+i+2;
        if(marker==0xe2 && n>=6) require(!tag(q,"MPF\0"),multi);
        i+=n;
    }
    require(end);
    require(std::all_of(f.begin()+i,f.end(),[](B v){return v==0 || v==255;}),multi);
    std::unique_ptr<void,decltype(&tj3Destroy)> jpeg(tj3Init(TJINIT_DECOMPRESS),tj3Destroy);
    require(jpeg && !tj3Set(jpeg.get(),TJPARAM_STOPONWARNING,1) &&
            !tj3DecompressHeader(jpeg.get(),f.data(),f.size()));
    require(tj3Get(jpeg.get(),TJPARAM_PRECISION)==8,depth);
    int color=tj3Get(jpeg.get(),TJPARAM_COLORSPACE);
    require(color==TJCS_GRAY || color==TJCS_RGB || color==TJCS_YCbCr,"不支持的 JPEG 色彩空间");
    im.allocate(tj3Get(jpeg.get(),TJPARAM_JPEGWIDTH),tj3Get(jpeg.get(),TJPARAM_JPEGHEIGHT));
    // TurboJPEG's accurate integer DCT, matching the illustration decoder.
    require(!tj3Set(jpeg.get(),TJPARAM_FASTDCT,0) &&
            !tj3Decompress8(jpeg.get(),f.data(),f.size(),im.rgba.data(),0,TJPF_RGBA));
}
} // namespace shp::input
