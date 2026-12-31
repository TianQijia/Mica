#pragma once
#include "../runtime/types.hpp"
#include "image_source_types.hpp"
#include <array>

// A standalone source-preserving GSC record. The GSC1 magic and .gsc
// extension stay stable; the reserved SRC1 mode distinguishes the new
// envelope from all legacy raster-only GSC1 modes. Existing readers fail
// on the unknown mode rather than silently presenting a different PNG.
namespace mica::gsc::source {
constexpr U magic=0x31435347u, marker=0x31435253u, bmpMarker=0x31504d42u, imageMarker=0x31474d49u, tiffMarker=0x31464954u; // GSC1SRC1 / GSC1BMP1 / GSC1IMG1 / GSC1TIF1
constexpr size_t headerBytes=68, maxOriginal=512u<<20, maxStream=maxOriginal+headerBytes;
constexpr size_t maxBatch=32u<<20, maxRows=96u<<20;
enum Method:U { raw=0, recipe=1, bytes=2, bmpRaster=3, jpegCpu=4, tiffRaster=5 };
inline U word(const Byte* p) { return U(p[0])|U(p[1])<<8|U(p[2])<<16|U(p[3])<<24; }
inline void put(Byte* p,U v) { for(unsigned i=0;i<4;++i)p[i]=Byte(v>>(8*i)); }
inline bool exact(const Byte* p,size_t n) { return p&&n>=8&&word(p)==magic&&(word(p+4)==marker||word(p+4)==bmpMarker||word(p+4)==imageMarker||word(p+4)==tiffMarker); }
struct Header {
    U sourceMarker=marker,method=0, original=0, payload=0, width=0,height=0,format=0,rows=0;
    std::array<Byte,32> digest{};
    static Header read(const Byte* p,size_t available,size_t fullLength) {
        check(exact(p,available)&&available>=headerBytes&&fullLength>=headerBytes&&fullLength<=maxStream,
              "Invalid GSC source header");
        Header h;
        h.sourceMarker=word(p+4);h.method=word(p+8);h.original=word(p+12);h.payload=word(p+16);
        h.width=word(p+20);h.height=word(p+24);h.format=word(p+28);h.rows=word(p+32);
        std::memcpy(h.digest.data(),p+36,h.digest.size());
        const bool bmp=h.sourceMarker==bmpMarker, image=h.sourceMarker==imageMarker, tiff=h.sourceMarker==tiffMarker;
        check((image?(h.method==raw||(h.method==jpegCpu&&h.format==image_source::jpeg)):
                    bmp?(h.method==raw||h.method==bmpRaster):tiff?h.method==tiffRaster:h.method<=bytes)&&
              h.original>=(image?2u:bmp?54u:tiff?8u:57u)&&h.original<=maxOriginal&&
              h.payload&&h.payload==fullLength-headerBytes&&
              (h.method==raw?h.payload==h.original:h.payload<h.original)&&
              (image?(!h.width&&!h.height&&!h.rows&&image_source::valid(h.format)):
                     h.width&&h.width<=32768&&h.height&&h.height<=32768&&h.rows&&h.rows<=maxOriginal),
              "Invalid GSC source lengths or dimensions");
        if(bmp){
            const U channels=h.format&0xffu;
            check((channels==3||channels==4)&&!(h.format&~0x1ffu)&&
                  h.rows==Wide((h.width*channels+3)&~U(3))*h.height&&h.rows<=h.original-54,
                  "Invalid GSC BMP geometry");
        }
        if(tiff){
            const U channels=h.format&255u;
            check((channels==1||channels==3||channels==4)&&!(h.format&~0x1ffu)&&
                  h.original<=(96u<<20)&&h.rows<=(64u<<20)&&h.rows<h.original&&
                  h.rows==Wide(h.width)*h.height*channels&&Wide(h.payload)+headerBytes<h.original,
                  "Invalid GSC TIFF geometry");
        }
        return h;
    }
    Bytes write(const Bytes& data) const {
        check(data.size()==payload&&data.size()<=maxOriginal,"Invalid GSC source payload");
        Bytes result(headerBytes+data.size());
        put(result.data(),magic);put(result.data()+4,sourceMarker);
        put(result.data()+8,method);put(result.data()+12,original);put(result.data()+16,payload);
        put(result.data()+20,width);put(result.data()+24,height);put(result.data()+28,format);
        put(result.data()+32,rows);
        std::memcpy(result.data()+36,digest.data(),digest.size());
        std::memcpy(result.data()+headerBytes,data.data(),data.size());
        (void)read(result.data(),result.size(),result.size());
        return result;
    }
};
}
