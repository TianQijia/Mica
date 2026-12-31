#pragma once
#include "../../common/picture.hpp"
#include <cstddef>
#include <iosfwd>

namespace shp {
// Scheduling hint only. Stop at the frame header, including progressive JPEGs.
uint64_t jpegFrameArea(std::istream& input,size_t bytes);
// Read a bounded 8-bit SOF0 frame header only, without decoding the scan.
bool jpegDimensions(const Bytes& file, uint32_t& w, uint32_t& h);

// Input and output must be distinct. Full byte-for-byte replay is mandatory.
// force allows an expanded result, still subject to the 160 MiB stream limit.
// Unsupported scans return false so the caller can preserve the original.
bool packJpeg(const Bytes& file, Bytes& encoded, bool force=false);
Bytes unpackJpeg(const Bytes& encoded, size_t expectedSize);

// Nine complete baseline JPEG files in row-major order. The recipe retains
// the destination header and integrity fields, never a redundant pixel stream.
bool jpegGridRecipe(const Bytes& target, const std::vector<const Bytes*>& parents,
                    Bytes& recipe);
Bytes jpegGridRestore(const Bytes& recipe, const std::vector<const Bytes*>& parents,
                      size_t expectedSize);
}
