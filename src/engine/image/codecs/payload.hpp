#pragma once
#include <cstddef>
#include <cstdint>

namespace shcodec {
// Use the TUR1 payload for small, sparse or indexed inputs, retaining the
// caller's format tag. Both directions use the same strip implementation.
int turboFallback(const char* tag,int mode,int threads,int w,int h,
                  const uint8_t* rgb,uint8_t** out,size_t* size);

// Private entry points for wrappers that already checked the 16-byte prefix.
// Keep the original stream base for band offsets. PRO1 supplies the actual
// scan dimensions, which may be transposed relative to its public header.
using Payload=int(int threads,const uint8_t* data,size_t size,int w,int h,uint8_t* rgb);
extern Payload turboPayload,fittedPayload,dictionaryPayload;
}
