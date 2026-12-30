#pragma once
#include "../archive/gpu.hpp"
#include <string>
#include <vector>

namespace shp {
// DXGI adapter numbers can change after connecting/disconnecting a GPU.
struct GpuAdapter { unsigned index,vendor; std::string name; };
std::vector<GpuAdapter> gpuAdapters();
std::string gpuDevices();
}
