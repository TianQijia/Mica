#pragma once
#include <cstddef>
#include <cstdint>

// The preview callback borrows tightly packed RGB and optional straight
// alpha for the duration of this synchronous call.
extern "C" int sh_preview(const char* src,int mode,
    void (*accept)(int,int,const std::uint8_t*,const std::uint8_t*,void*),
    void* context,char* msg,std::size_t cap);
extern "C" int sh_run(const char* src,const char* dest,int mode,int action,char* msg,std::size_t cap);

namespace shstudio {
struct ImageInfo {
    std::uint32_t w,h;
    std::size_t bytes;
    bool alpha;
    const char* magic; // null for an ordinary image
    const char* label;
};
// Inspection checks the structure and file checksum. Verification also
// requires a recognized SHC stream and validates the decoded pixels.
ImageInfo inspect(const char* path,int mode,bool verify);
}
