#pragma once
#include "gsc_source_layout.hpp"
#include "verification.hpp"

namespace mica::gsc::source {
// Recognizable non-PNG/BMP sources are archived opaquely. Baseline JPEG may
// additionally use the existing, explicitly CPU-only reversible JER1 codec.
Bytes encodeCommonImage(const Bytes& input,bool fast=false);
Bytes encodeCommonImage(const Bytes& input,bool fast,const OriginalDigest& digest);
Bytes decodeCommonImage(const Bytes& stream);
Bytes decodeCommonPayload(const Header& h,Bytes payload,const ReadOptions& task);
Bytes tryJpegRecipe(const Bytes& input,const OriginalDigest* digest=nullptr);
Bytes restoreJpegRecipe(const Bytes& stream,U original,const std::array<Byte,32>& digest);
inline const char* sourceExtension(const Header& h){
    if(h.sourceMarker==imageMarker)return image_source::extension(h.format);
    if(h.sourceMarker==tiffMarker)return ".tiff";
    return h.sourceMarker==bmpMarker?".bmp":".png";
}
inline const char* methodName(const Header& h,bool cpu=false){
    switch(h.method){
        case raw:return "store-original";
        case recipe:return cpu?"GPB1-CPU":"GPB1-GPU";
        case bytes:return cpu?"GSC1-bytes-CPU":"GSC1-bytes-GPU";
        case bmpRaster:return cpu?"BMP1-CPU":"BMP1-GPU";
        case jpegCpu:return "JER1-CPU";
        case tiffRaster:return cpu?"TIF1-CPU":"TIF1-GPU";
        default:return "unknown";
    }
}
}
