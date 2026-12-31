#pragma once
#include "../runtime/types.hpp"

// Source-preserving layout of a static, uncompressed Windows BMP.
// Never convert channel order, alpha, row order or alignment bytes.
namespace mica::gsc::bmp {
inline U le32(const Byte* p) { return U(p[0])|U(p[1])<<8|U(p[2])<<16|U(p[3])<<24; }
inline U le16(const Byte* p) { return U(p[0])|U(p[1])<<8; }
inline bool signature(const Byte* p,size_t n) {return p&&n>=2&&p[0]=='B'&&p[1]=='M';}
struct Layout {
    U width,height,channels,stride,offset,raster;
    bool topDown;
    static Layout readHeader(const Byte* p,size_t available,size_t n) {
        check(signature(p,available)&&available>=54&&n>=54&&n<=size_t(512u<<20),"Invalid BMP source length or magic");
        const U declared=le32(p+2),offset=le32(p+10),dib=le32(p+14);
        check(dib==40||dib==52||dib==56||dib==108||dib==124,"Unsupported BMP DIB header");
        check(size_t(dib)+14<=n&&offset>=14+dib&&offset<=n,"Invalid BMP raster offset");
        const U width=le32(p+18),signedHeight=le32(p+22),bpp=le16(p+28);
        const bool topDown=(signedHeight>>31)!=0;
        const U height=topDown?U(0)-signedHeight:signedHeight;
        check(width&&width<=32768&&height&&height<=32768&&
              le16(p+26)==1&&(bpp==24||bpp==32)&&le32(p+30)==0,
              "Unsupported BMP: expected 24/32-bit BI_RGB");
        const U channels=bpp/8,stride=(width*channels+3)&~U(3);
        const Wide raster=Wide(stride)*height,end=Wide(offset)+raster;
        check(raster<=size_t(512u<<20)&&end<=n,"BMP raster exceeds source length");
        const U imageLength=le32(p+34);
        check(!imageLength||imageLength==raster,"Invalid BMP raster length");
        check(declared>=end&&declared<=n,"Invalid BMP declared file length");
        return {width,height,channels,stride,offset,U(raster),topDown};
    }
    static Layout read(const Byte* p,size_t n) {return readHeader(p,n,n);}
};
}
