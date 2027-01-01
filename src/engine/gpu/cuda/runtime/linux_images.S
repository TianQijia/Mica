// GNU as and Clang's integrated assembler both support .incbin. Do not
// translate several MiB of native code to C++ literals or ship sidecar files.
.section .rodata.mica_cuda,"a",@progbits
#define MICA_IMAGE(id, path)                         \
    .balign 16;                                      \
    .globl mica_cuda_image_##id;                     \
    .hidden mica_cuda_image_##id;                    \
    .type mica_cuda_image_##id, @object;             \
    mica_cuda_image_##id:;                           \
    .incbin path;                                    \
    .size mica_cuda_image_##id, .-mica_cuda_image_##id;
#include "cuda_images.inc"
.section .note.GNU-stack,"",@progbits
