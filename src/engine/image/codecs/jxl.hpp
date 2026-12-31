#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace shjxl {
bool matches(const uint8_t* data,size_t size) noexcept;
// Static JPEG XL input, stored scan order, straight RGBA8.
bool decode(const uint8_t* data,size_t size,uint32_t& w,uint32_t& h,
            std::vector<uint8_t>& rgba,std::string& reason);
}

// JXL1 stores an effort (1, 3 or 7), dimensions, then lossless RGB JPEG XL.
// The SHC container owns the pixel and file checksums and any alpha plane.
extern "C" {
int jxl_encode(int effort,int threads,int w,int h,const uint8_t* rgb,uint8_t** out,size_t* size);
int jxl_decode(int threads,const uint8_t* data,size_t size,int w,int h,uint8_t* rgb);
void jxl_free(uint8_t* data);
}
