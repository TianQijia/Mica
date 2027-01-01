#pragma once
#include "backend.hpp"
// A CPU-only build never includes a device driver. A combined build
// compiles the same public codec with one native GPU and the CPU backend.
#if defined(MICA_METAL) && defined(MICA_CUDA)
#error "Choose the GPU driver appropriate for this platform"
#elif defined(MICA_METAL)
#define MICA_GSC_DEVICE 1
#include "../../metal/runtime/driver.hpp"
#elif defined(MICA_CUDA)
#define MICA_GSC_DEVICE 1
#include "../../cuda/runtime/driver.hpp"
#elif !defined(MICA_GSC_CPU)
#error "Enable at least one of MICA_GSC_CPU, MICA_METAL or MICA_CUDA"
#endif
