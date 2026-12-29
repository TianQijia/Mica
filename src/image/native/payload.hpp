#pragma once
#include <cstddef>
#include <cstdint>

namespace shcodec {
// Private entry points for wrappers that already checked the 16-byte prefix.
// Keep the original stream base for band offsets. PRO1 supplies the actual
// scan dimensions, which may be transposed relative to its public header.
using Payload=int(int threads,const uint8_t* data,size_t size,int w,int h,uint8_t* rgb);
extern Payload fittedPayload,dictionaryPayload;
}
