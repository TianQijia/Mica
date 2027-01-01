// Embed the actual file bytes in the executable. The generated list is shared
// by the assembler and the dispatch table so a reduced SM list stays valid.
#include "platform.hpp"

namespace mica::gsc::cuda {
#define MICA_IMAGE(id, path) extern "C" const unsigned char mica_cuda_image_##id[];
#include "cuda_images.inc"
#undef MICA_IMAGE

const void* image(int id) {
    switch (id) {
#define MICA_IMAGE(number, path) case number: return mica_cuda_image_##number;
#include "cuda_images.inc"
#undef MICA_IMAGE
    default: return nullptr;
    }
}
}
