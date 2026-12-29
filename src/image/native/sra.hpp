#pragma once
// SRA1: magic, little-endian innerLength, width, height; a complete RGB
// SHC including both CRCs; a zlib-compressed straight alpha plane; CRC32 of
// the decoded alpha plane; CRC32 of every preceding byte. Never recursive.
#include <cstddef>
#include <cstdint>
#include "../../image_limits.hpp"
#include <cstring>
#include <zlib.h>

namespace shalpha {
inline uint32_t get32(const uint8_t* p) {
    return uint32_t(p[0]) | uint32_t(p[1])<<8 | uint32_t(p[2])<<16 | uint32_t(p[3])<<24;
}
inline uint32_t crc(const uint8_t* p,size_t n) {
    return uint32_t(crc32(0,p,uInt(n)));
}
inline bool matches(const uint8_t* file,size_t n) {
    return file && n>=4 && !std::memcmp(file,"SRA1",4);
}
// Validate the outer envelope before exposing a bounded inner span. The RGB
// codec remains responsible for identifying and validating that inner stream.
inline int unwrap(const uint8_t* file,size_t n,const uint8_t*& inner,size_t& size,
                  uint32_t& w,uint32_t& h) {
    if(!file) return 1;
    if(n<16+29+8+8 || n>512u*1024*1024) return 3;
    if(!matches(file,n)) return 2;
    const uint32_t span=get32(file+4), width=get32(file+8), height=get32(file+12);
    if(span<29 || span>n-32 || !shlimit::dimensions(width,height)) return 3;
    if(matches(file+16,span)) return 2;
    if(width!=get32(file+24) || height!=get32(file+28)) return 3;
    if(crc(file,n-4)!=get32(file+n-4)) return 5;
    inner=file+16;
    size=span;
    w=width;
    h=height;
    return 0;
}
inline int decode_unwrapped(const uint8_t* file,size_t n,const uint8_t* inner,size_t length,
                            uint32_t w,uint32_t h,uint8_t* alpha,size_t capacity) {
    if(!file || !inner || !alpha) return 1;
    if(n<16+29+8+8 || length>n-32) return 3;
    const size_t pixels=size_t(w)*h, packed=n-24-length;
    if(capacity<pixels) return 4;
    uLongf output=pixels;
    uLong input=packed;
    if(uncompress2(alpha,&output,inner+length,&input)!=Z_OK ||
       output!=pixels || input!=packed) return 6;
    return crc(alpha,pixels)==get32(file+n-8) ? 0 : 7;
}
inline int decode(const uint8_t* file,size_t n,uint8_t* alpha,size_t capacity) {
    if(!alpha) return 1;
    const uint8_t* inner;
    size_t length;
    uint32_t w,h;
    int status=unwrap(file,n,inner,length,w,h);
    if(status) return status;
    return decode_unwrapped(file,n,inner,length,w,h,alpha,capacity);
}
}
