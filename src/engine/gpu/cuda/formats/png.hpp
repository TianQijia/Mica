#pragma once
#include "../runtime/driver.hpp"

namespace mica::cuda::png {
// GSC1 exports a single IDAT containing zlib stored blocks. Validate the
// same bound in both directions before allocating an image on the device.
struct ExportLayout { U blocks, compressed, bytes; };
ExportLayout exportLayout(U width, U height, U channels);

// Offsets address chunk type bytes. IDAT data is concatenated without
// changing its order, even when a chunk boundary cuts through a code.
struct Chunk { U offset, size, idat; };
struct File {
    U width = 0, height = 0, depth = 0, type = 0, adam = 0;
    U palette = 0, colors = 0, trns = 0, transparency = 0;
    U compressed = 0;
    std::vector<Chunk> chunks;
    explicit File(const Bytes& input);
    U components() const { return type == 6 ? 4 : type == 2 ? 3 : type == 4 ? 2 : 1; }
    U row(U w) const { return (w * components() * depth + 7) / 8; }
    U output() const { return type == 4 || type == 6 || trns ? 4 : 3; }
};
static_assert(sizeof(Chunk) == 12);
}
