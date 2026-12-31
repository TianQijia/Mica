#pragma once
// Direct tests intentionally bypass archive cost selection. Even an IDAT
// whose recipe costs more than the source must round-trip here.
#include "../png_codec.hpp"
#include <zlib.h>
#include <cstdlib>

namespace mica::cuda::png::test {
inline Bytes compressRows(Bytes& rows, int level, int strategy, int flush) {
    z_stream s{};
    check(deflateInit2(&s, level, Z_DEFLATED, 15, 8, strategy) == Z_OK, "zlib test setup");
    Bytes bytes(compressBound(uLong(rows.size())) + 128);
    s.next_out = bytes.data();
    s.avail_out = uInt(bytes.size());
    s.next_in = rows.data();
    s.avail_in = uInt(rows.size() / 2);
    const bool first = deflate(&s, flush) == Z_OK && !s.avail_in;
    s.avail_in = uInt(rows.size() - rows.size() / 2);
    const bool last = deflate(&s, Z_FINISH) == Z_STREAM_END;
    bytes.resize(s.total_out);
    const bool closed = deflateEnd(&s) == Z_OK;
    check(first && last && closed, "zlib fixture compression");
    return bytes;
}

inline void replay(Context& ctx) {
    std::vector<Image> images;
    Bytes idat, expected;
    auto add = [&](const Bytes& data, U w, U h, U channels) {
        images.push_back({U(idat.size()), U(data.size()), w, h, channels});
        idat.insert(idat.end(), data.begin(), data.end());
    };
    // One zero literal, the alternate spelling 284+31 of length 258 at
    // distance 1, EOB and four nonzero padding bits. Preserve every bit.
    add({0x78,0x01,0x63,0x18,0xf9,0x00,0xf0,0x01,0x03,0x00,0x01}, 258, 1, 1);
    expected.resize(258);
    constexpr int strategies[]{Z_DEFAULT_STRATEGY, Z_FILTERED, Z_RLE, Z_HUFFMAN_ONLY, Z_FIXED};
    constexpr int flushes[]{Z_BLOCK, Z_SYNC_FLUSH, Z_FULL_FLUSH};
    for (U i = 0; i < 25; ++i) {
        U w = 63 + i % 5, h = 129 + i * 2, c = 1 + (i & 3);
        const U stride = w * c;
        Bytes raw;
        Bytes pic(size_t(stride) * h);
        for (U y = 0; y < h; ++y) {
            const U f = (i + y) % 5;
            raw.push_back(Byte(f));
            for (U x = 0; x < stride; ++x) {
                U at = y * stride + x;
                int a = x >= c ? pic[at - c] : 0;
                int b = y ? pic[at - stride] : 0;
                int d = y && x >= c ? pic[at - stride - c] : 0;
                int p = a + b - d;
                int da = std::abs(p - a), db = std::abs(p - b), dd = std::abs(p - d);
                int paeth = da <= db && da <= dd ? a : db <= dd ? b : d;
                int pred[] = {0, a, b, (a + b) / 2, paeth};
                pic[at] = Byte(x * 7 + y * 13 + x * y % (3 + i));
                raw.push_back(Byte(pic[at] - pred[f]));
            }
        }
        expected.insert(expected.end(), pic.begin(), pic.end());
        auto z = compressRows(raw, i % 6 ? 6 : 0, strategies[i % 5], flushes[i % 3]);
        add(z, w, h, c);
    }
    Buffer source(ctx);
    U bytes = U(idat.size()), pixels = U(expected.size());
    ctx.upload(source.reserve(bytes), idat.data(), bytes);
    Codec png(ctx);
    auto initial = png.prepare(source.data(), bytes, images);
    Bytes canvas(pixels);
    ctx.download(canvas.data(), png.pixels(), pixels);
    check(canvas == expected, "Wrong CUDA PNG scanline samples");
    std::vector<U> keep(images.size(), 1);
    for (size_t i = 2; i < keep.size(); i += 5) keep[i] = 0;
    auto records = png.finish(source.data(), bytes, images, keep);
    U length = 0, end = 0;
    std::vector<Slice> selected;
    std::vector<Image> entries;
    for (size_t i = 0; i < images.size(); ++i) {
        auto& r = records[i];
        check(!initial[i].status && initial[i].pixelOffset == r.pixelOffset, "Bad CUDA PNG preparation");
        if (!keep[i]) {
            check(r.status && !r.recipeBytes, "Unrequested PNG recipe");
            continue;
        }
        check(!r.status && r.recipeBytes && r.recipeOffset == length, "Missing CUDA PNG recipe");
        entries.push_back(images[i]);
        selected.push_back(r);
        length += r.recipeBytes;
        end = images[i].offset + images[i].bytes;
    }
    auto decode = [&] { return png.decode(png.pixels(), pixels, png.recipes(), length, entries, selected); };
    auto status = decode();
    Bytes restored(end);
    ctx.download(restored.data(), png.idat(), end);
    for (size_t i = 0; i < entries.size(); ++i) {
        const auto& j = entries[i];
        check(!status[i] && !std::memcmp(restored.data() + j.offset, idat.data() + j.offset, j.bytes),
              "CUDA PNG changed original DEFLATE bytes");
    }
    // Reject malformed headers, checksums, filters and directory fields.
    // One failed recipe must not taint the rest of its device batch.
    for (U offset : {0u, 4u, 8u, 12u, 19u, 20u, 23u, 24u, 28u, 32u, 33u}) {
        Byte value = 0;
        ctx.download(&value, png.recipes() + offset, 1);
        Byte bad = value ^ 128;
        ctx.upload(png.recipes() + offset, &bad, 1);
        auto fail = decode();
        check(fail.front() && std::none_of(fail.begin() + 1, fail.end(), [](U e) { return e; }),
              "Incorrect CUDA PNG recipe error isolation");
        ctx.upload(png.recipes() + offset, &value, 1);
    }
    idat[images.front().bytes - 1] ^= 1;
    ctx.upload(source.data(), idat.data(), images.front().bytes);
    auto bad = png.decodePixels(source.data(), images.front().bytes, {images.front()});
    check(bad.front().status, "Accepted a broken PNG Adler-32");
}
}
