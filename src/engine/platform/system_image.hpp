#pragma once
#include "../image/input/convert.hpp"
#include "../common/image_limits.hpp"
#include <stdexcept>

// The caller validates the container and handles format-specific details
// shared by both platforms. The OS only supplies an unrotated, straight
// RGBA8 frame. Fail rather than silently discarding precision or alpha.
namespace shp::system_image {
constexpr const char* damaged="图片数据不完整或格式异常";
constexpr const char* multi="多帧、动画或含附加影像";
constexpr const char* depth="高位深或浮点图像";
inline void require(bool ok,const char* why=damaged) { if(!ok) throw why; }
inline void dimensions(uint32_t w,uint32_t h,size_t bytes) {
    if(!shlimit::fits(w,h,bytes))throw std::runtime_error(shlimit::reason(w,h,bytes));
}

struct Raster : RasterData {
    size_t fileBytes=0;
    bool hasStraightAlpha=false;
    void allocate(unsigned x,unsigned y) {
        dimensions(x,y,fileBytes);
        w=x; h=y;
        rgba.resize(size_t(x)*y*4);
    }
};

void decode(const Bytes& file,Raster& im);
} // namespace shp::system_image
