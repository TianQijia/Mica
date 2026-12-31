#pragma once
#include "gsc_source_layout.hpp"

namespace mica::gsc::source {
// Recognizable non-PNG/BMP sources are archived opaquely. Baseline JPEG may
// additionally use the existing, explicitly CPU-only reversible JER1 codec.
Bytes encodeCommonImage(const Bytes& input,bool fast=false);
Bytes decodeCommonImage(const Bytes& stream);
Bytes tryJpegRecipe(const Bytes& input);
Bytes restoreJpegRecipe(const Bytes& stream,U original,const std::array<Byte,32>& digest);
inline const char* sourceExtension(const Header& h){
    if(h.sourceMarker==imageMarker)return image_source::extension(h.format);
    if(h.sourceMarker==tiffMarker)return ".tiff";
    return h.sourceMarker==bmpMarker?".bmp":".png";
}
inline const char* methodName(const Header& h){
    switch(h.method){
        case raw:return "store-original";
        case recipe:return "GPB1-GPU";
        case bytes:return "GSC1-bytes-GPU";
        case bmpRaster:return "BMP1-GPU";
        case jpegCpu:return "JER1-CPU";
        case tiffRaster:return "TIF1-GPU";
        default:return "unknown";
    }
}
}
