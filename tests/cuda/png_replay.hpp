#pragma once
// Direct tests intentionally bypass archive cost selection. Even an IDAT
// whose recipe costs more than the source must round-trip here.
#include "../../src/engine/gpu/cuda/formats/mpr1.hpp"
#include "../../src/engine/gpu/cuda/formats/png.hpp"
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

inline void exportBounds() {
    // Exercise the two sides of the export limit without a 512 MiB allocation.
    constexpr U limit = 512u << 20;
    for (auto layout : {exportLayout(6421, 27867, 3), exportLayout(14265, 9408, 4)})
        check(layout.blocks == 8192 && layout.bytes == limit - 1 && layout.compressed == layout.bytes - 57,
              "Incorrect CUDA PNG export size near 512 MiB");
    for (U c : {3u, 4u}) {
        bool refused = false;
        try {
            if (c == 3) exportLayout(6363, 28121, c);
            else exportLayout(7030, 19090, c);
        } catch (const Error& e) {
            refused = std::strstr(e.what(), "512 MiB") != nullptr;
        }
        check(refused, "CUDA PNG export would exceed the limit by one byte");
    }
}

inline void checkpoints(Context& ctx) {
    // Each empty stored block costs two units of the direct kernel's 65536
    // budget. Resume one stream inside a fixed block and one at its start.
    // A third, adjacent stream must still produce a normal archive recipe.
    Bytes data, expected;
    std::vector<Image> jobs;
    for (U empty : {32767u, 32768u, 0u}) {
        Bytes row(129);
        for (U i = 1; i < row.size(); ++i) row[i] = Byte(empty + i % 32);
        auto z = compressRows(row, 6, Z_FIXED, Z_NO_FLUSH);
        check((z[2] & 6) == 2, "Expected a fixed DEFLATE block");
        jobs.push_back({U(data.size()), U(z.size()) + 5 * empty, 128, 1, 1});
        data.insert(data.end(), z.begin(), z.begin() + 2);
        for (U i = 0; i < empty; ++i) data.insert(data.end(), {0, 0, 0, 255, 255});
        data.insert(data.end(), z.begin() + 2, z.end());
        expected.insert(expected.end(), row.begin() + 1, row.end());
    }
    Buffer source(ctx);
    ctx.upload(source.reserve(data.size()), data.data(), data.size());
    Codec png(ctx);
    auto read = png.decodePixels(source.data(), U(data.size()), jobs);
    for (auto& slice : read) check(!slice.status, "CUDA PNG checkpoint did not resume");
    Bytes pixels(expected.size());
    ctx.download(pixels.data(), png.pixels(), pixels.size());
    check(pixels == expected, "CUDA PNG checkpoint changed scanlines");
    auto records = png.encode(source.data(), U(data.size()), jobs);
    check(records[0].status && !records[0].recipeBytes && records[1].status && !records[1].recipeBytes &&
          !records[2].status && records[2].recipeBytes, "CUDA PNG replay index did not isolate large streams");
}

inline void windowed(Context& ctx) {
    // 512 KiB filtered, with matches both within and across 32 KiB stripes.
    // Four extra MiB fit only the windowed predictor, even on larger cards.
    Bytes rows(32 * 16384);
    U seed = 81231;
    for (U i = 0; i < rows.size(); ++i) {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        U x = i % 16384;
        if (x) rows[i] = x <= 4096 ? Byte(seed) : rows[i - 4096];
        if (i >= 16384 && x < 300) rows[i] = rows[i - 16384];
    }
    auto z = compressRows(rows, 9, Z_DEFAULT_STRATEGY, Z_SYNC_FLUSH);
    const std::vector<Image> jobs{{0, U(z.size()), 5461, 32, 3}};
    Buffer src(ctx);
    ctx.upload(src.reserve(z.size()), z.data(), z.size());
    Codec encoder(ctx), decoder(ctx);
    auto slices = encoder.encode(src.data(), U(z.size()), jobs);
    check(!slices[0].status, "Missing windowed replay fixture");
    const auto before = ctx.allocated;
    struct Reset {
        Context& ctx;
        size_t limit;
        ~Reset() { ctx.limit = limit; }
    } restore{ctx, ctx.limit};
    ctx.limit = std::min(ctx.limit, before + (4u << 20));
    auto status = decoder.decode(encoder.pixels(), U(rows.size()) - 32, encoder.recipes(),
                                 slices[0].recipeBytes, jobs, slices);
    Bytes result(z.size());
    ctx.download(result.data(), decoder.idat(), result.size());
    check(!status[0] && result == z, "Windowed PNG replay changed the IDAT stream");
    decoder.release();
    check(ctx.allocated == before, "CUDA PNG replay retained device memory after release");
}

inline void replay(Context& ctx) {
    exportBounds();
    checkpoints(ctx);
    windowed(ctx);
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
    const auto lastFilter = png.recipes() + selected.back().recipeOffset + 32 + entries.back().height - 1;
    Byte saved = 0, invalid = 5;
    ctx.download(&saved, lastFilter, 1);
    ctx.upload(lastFilter, &invalid, 1);
    auto failed = decode();
    check(failed.back() && std::none_of(failed.begin(), failed.end() - 1, [](U e) { return e; }),
          "Invalid PNG filter affected another image");
    ctx.upload(lastFilter, &saved, 1);
    check(decode() == status, "PNG replay did not recover after a filter error");
    idat[images.front().bytes - 1] ^= 1;
    ctx.upload(source.data(), idat.data(), images.front().bytes);
    auto bad = png.decodePixels(source.data(), images.front().bytes, {images.front()});
    check(bad.front().status, "Accepted a broken PNG Adler-32");
}
}
