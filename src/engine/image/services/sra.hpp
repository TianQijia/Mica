#pragma once
// SRA1: magic, little-endian innerLength, width, height; a complete RGB
// SHC including both CRCs; a zlib-compressed straight alpha plane; CRC32 of
// the decoded alpha plane; CRC32 of every preceding byte. Never recursive.
#include <cstddef>
#include <cstdint>
#include "../../common/image_limits.hpp"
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
// Non-owning ranges into the original file. Check the inner stream only
// after recognizing its signature (Studio also opens ordinary images).
struct Stream {
    const uint8_t* inner=nullptr;
    size_t innerSize=0;
    const uint8_t* alpha=nullptr;
    size_t packed=0;
    uint32_t w=0,h=0;

    int check() {
        if(innerSize<29 || innerSize>512u*1024*1024)return 3;
        w=get32(inner+8);h=get32(inner+12);
        if(!shlimit::dimensions(w,h))return 3;
        if(crc(inner,innerSize-4)!=get32(inner+innerSize-4))return 5;
        const auto preset=get32(inner+4);
        if(!std::memcmp(inner,"JXL1",4)&&preset!=1&&preset!=3&&preset!=7)return 6;
        if(!std::memcmp(inner,"WBP1",4)&&(preset||w>16383||h>16383))return 6;
        return 0;
    }
};
inline int unwrap(const uint8_t* file,size_t n,Stream& stream) {
    if(!file) return 1;
    if(!matches(file,n)) {
        stream={file,n};
        return 0;
    }
    if(n<16+29+8+8 || n>512u*1024*1024) return 3;
    const uint32_t span=get32(file+4), width=get32(file+8), height=get32(file+12);
    if(span<29 || span>n-32 || !shlimit::dimensions(width,height)) return 3;
    if(matches(file+16,span)) return 2;
    if(width!=get32(file+24) || height!=get32(file+28)) return 3;
    if(crc(file,n-4)!=get32(file+n-4)) return 5;
    stream={file+16,span,file+16+span,n-24-span,width,height};
    return 0;
}
inline int decode_unwrapped(const Stream& stream,uint8_t* alpha,size_t capacity) {
    if(!alpha || !stream.alpha) return 1;
    const size_t pixels=size_t(stream.w)*stream.h;
    if(capacity<pixels) return 4;
    uLongf output=pixels;
    uLong input=stream.packed;
    if(uncompress2(alpha,&output,stream.alpha,&input)!=Z_OK ||
       output!=pixels || input!=stream.packed) return 6;
    return crc(alpha,pixels)==get32(stream.alpha+stream.packed) ? 0 : 7;
}
}
