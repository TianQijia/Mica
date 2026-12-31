#include "png_file.hpp"
#include "../engine/common/image_limits.hpp"

namespace mica::cuda::png {
namespace {
constexpr U maxFile = 512u << 20;
U big(const Byte* p) { return U(p[0]) << 24 | U(p[1]) << 16 | U(p[2]) << 8 | p[3]; }
}
ExportLayout exportLayout(U width, U height, U channels) {
    check(shlimit::dimensions(width, height) && (channels == 3 || channels == 4),
          "Invalid GSC1 PNG export dimensions");
    const Wide rows = (Wide(width) * channels + 1) * height;
    const Wide blocks = (rows + 65534) / 65535;
    const Wide compressed = rows + 5 * blocks + 6;
    const Wide bytes = 57 + compressed;
    check(bytes <= maxFile, "GSC1 PNG export would exceed 512 MiB. Use a smaller image or archive the original PNG.");
    return {U(blocks), U(compressed), U(bytes)};
}
File::File(const Bytes& input) {
    check(input.size() <= maxFile, "PNG input exceeds 512 MiB");
    check(input.size() >= 57 &&
          std::memcmp(input.data(), "\211PNG\r\n\032\n", 8) == 0, "Expected a static PNG file");
    U pos = 8;
    bool started = false, ended = false;
    while (pos + 12 <= input.size()) {
        const auto* p = input.data() + pos;
        auto size = big(p);
        check(size <= input.size() - pos - 12 && chunks.size() < (1u << 20), "Invalid PNG chunk length");
        for (int i=4; i<8; ++i) {
            U c = p[i] & ~32u;
            check(c >= 'A' && c <= 'Z', "Invalid PNG chunk type");
        }
        check(!(p[6] & 32), "Invalid PNG reserved bit");
        auto tag = [&](const char* name) { return std::memcmp(p + 4, name, 4) == 0; };
        auto data = p + 8;
        chunks.push_back({pos + 4, size, UINT32_MAX});
        if (started && !tag("IDAT")) ended = true;
        if (tag("IHDR")) {
            check(pos == 8 && size == 13, "Invalid IHDR");
            width = big(data);
            height = big(data + 4);
            depth = data[8];
            type = data[9];
            adam = data[12];
            check(shlimit::dimensions(width,height) && shlimit::fits(width,height,input.size()),
                  "PNG image exceeds dimensions or host memory budget");
            check(!data[10] && !data[11] && adam <= 1, "Unsupported PNG compression, filter or interlacing");
            check((type == 0 || type == 2 || type == 3 || type == 4 || type == 6) &&
                  (depth == 8 || ((type == 0 || type == 3) && (depth == 1 || depth == 2 || depth == 4))),
                  "GSC1 needs an 8-bit or packed low-depth PNG");
        } else if (!width) throw Error("PNG lacks its initial IHDR");
        else if (tag("PLTE")) {
            check(!started && !palette && !trns && type != 0 && type != 4 && size && size <= 768 && !(size % 3),
                  "Invalid PNG palette");
            palette = pos + 8;
            colors = size / 3;
            check(type != 3 || colors <= (1u << depth), "Palette exceeds PNG bit depth");
        } else if (tag("tRNS")) {
            check(!started && !trns && ((type == 3 && palette && size && size <= colors) ||
                  (type == 2 && size == 6) || (type == 0 && size == 2)), "Invalid PNG transparency");
            trns = pos + 8;
            transparency = size;
            if (type != 3) for (U i=0;i<size;i+=2)
                check(!data[i] && data[i+1] < (1u << depth), "PNG transparency out of range");
        } else if (tag("IDAT")) {
            check(!ended && (type != 3 || palette), "Invalid PNG IDAT order");
            started = true;
            chunks.back().idat = compressed;
            compressed += size;
        } else if (tag("IEND")) {
            check(!size && compressed >= 8 && pos + 12 == input.size(), "Invalid PNG end");
            return;
        } else {
            check(!tag("acTL") && !tag("fcTL") && !tag("fdAT"), "Animated PNG is unsupported");
            check(p[4] & 32, "Unknown critical PNG chunk");
        }
        pos += size + 12;
    }
    throw Error("Missing PNG end");
}
}
