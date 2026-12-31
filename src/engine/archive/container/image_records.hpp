#pragma once
#include "index.hpp"
#include "../../image/services/modes.hpp"
#include <string_view>

namespace shp {
using PixelMode=shmode::Id;
const char* tagFor(Kind kind);
bool knownTag(std::string_view tag);
Kind rootKind(const Bytes& data);
bool readImage(const Bytes& data,Picture& image,u32 expectedW=0,u32 expectedH=0);
Bytes encode(const Picture& image,PixelMode mode=shmode::Fusion);
void framePart(Bytes& data,const Bytes& part,size_t limit);
Bytes shcFrame(const char* signature,u32 w,u32 h,const Bytes& source);
void sealFrame(Bytes& frame,const Bytes& source);
Bytes readJpg(const Bytes& data,const Entry& e);
Bytes readExtended(const Bytes& data,const Entry& e);
}
