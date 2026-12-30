#ifndef SHC_DECODE_H
#define SHC_DECODE_H
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

enum shc_status {
    SHC_OK = 0,
    SHC_INVALID_ARGUMENT = 1,
    SHC_UNSUPPORTED = 2,
    SHC_INVALID_SIZE = 3,
    SHC_BUFFER_TOO_SMALL = 4,
    SHC_FILE_CHECKSUM = 5,
    SHC_INVALID_STREAM = 6,
    SHC_PIXEL_CHECKSUM = 7,
    SHC_OUT_OF_MEMORY = 8
};

#if defined(_WIN32) && defined(SHC_BUILD_DLL)
#define SHC_API __declspec(dllexport)
#elif defined(__GNUC__)
#define SHC_API __attribute__((visibility("default")))
#else
#define SHC_API
#endif

/* src is a complete, immutable .shc file (maximum 512 MiB). Checks the
   container CRC and structural dimensions independent of available memory.
   Native limit: 32,768 per side, 2^28 total pixels. WebAssembly: 32 MP.
   Successful inspection does not imply a
   decodable pixel stream. No ownership transfers; use distinct buffers. */
SHC_API int shc_info(const unsigned char *src, size_t n,
                     unsigned *width, unsigned *height);

/* Packed top-down RGB8, stride width * 3. Provide capacity >= width*height*3
   bytes, disjoint from src. threads is a 1..8 scheduling hint. Results must
   be discarded on error. Also validates file and reconstructed pixel CRCs.
   SRA1 alpha is validated but omitted. RGB values are unchanged even
   where pixels are transparent. Independent buffers may be used concurrently.
   Native decoding can return SHC_OUT_OF_MEMORY before allocating in low
   memory conditions, even for an image that passed shc_info. */
SHC_API int shc_decode(const unsigned char *src, size_t n,
                       unsigned char *rgb, size_t capacity, int threads);
/* Packed straight RGBA8, top-down stride width * 4. Provide at least
   width*height*4 bytes. RGB-only files get A=255. All other rules above apply. */
SHC_API int shc_decode_rgba(const unsigned char *src, size_t n,
                            unsigned char *rgba, size_t capacity, int threads);
#undef SHC_API

#ifdef __cplusplus
}
#endif
#endif
