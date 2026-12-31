#pragma once
// Both drivers expose the same ordered dispatch, buffer and readback API.
// A binary selects exactly one device backend at build time.
#if defined(MICA_METAL)
#include "../../metal/runtime/driver.hpp"
#elif defined(MICA_CUDA)
#include "../../cuda/runtime/driver.hpp"
#else
#error "GSC1 requires a native GPU backend"
#endif
