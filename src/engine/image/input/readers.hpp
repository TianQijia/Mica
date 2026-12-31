#pragma once
#include "convert.hpp"
#include "../../common/image_bytes.hpp"
#include "../../platform/system_image.hpp"
#include <cstring>

namespace shp::input {
using system_image::Raster;
using system_image::damaged;
using system_image::depth;
using system_image::dimensions;
using system_image::multi;
using system_image::require;
using B=uint8_t;
constexpr size_t maxBytes=maxImageSourceBytes;

using image_bytes::be;
using image_bytes::le;
using image_bytes::tag;

bool isPng(const Bytes& file);
void readPng(const Bytes& file,Raster& image);
void readWebp(const Bytes& file,Raster& image);
void readJpeg(const Bytes& file,Raster& image);
bool bitmapPixels(const Bytes& file,Raster& image);
bool hasHeifAlpha(const Bytes& file);
void checkGifFrame(const Bytes& file,Raster& image);
}
