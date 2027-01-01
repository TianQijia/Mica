#pragma once
#include "viewer.hpp"
#include <filesystem>
#include <windows.h>

namespace mica::win2 {
// Owned, top-down DXGI_FORMAT_B8G8R8A8_UNORM with premultiplied alpha.
struct Surface {
    UINT width = 0, height = 0, stride = 0;
    std::vector<unsigned char> bgra;
};

// The caller owns the worker's COM apartment. Decode the first image only.
// maxBytes includes the input plus decoded and display-sized buffers.
// The caller checks its request ticket again before presenting the result.
Surface decodePreview(gsc::Preview&& input, const gsc::ReadOptions& options);
Surface decodeFile(const std::filesystem::path& path, const gsc::ReadOptions& options);
} // namespace mica::win2
