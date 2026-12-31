// GPB1 preserves the PNG shell (including original chunk sizes, order and
// CRCs). Only IDAT data bytes are replaced. Pixels are never mapped to host.
#include "archive_png.hpp"
#include "png_codec.hpp"
#include "png_file.hpp"

namespace mica::cuda {
namespace {
using std::vector;
constexpr U maxFiles = 512, maxInput = 32u << 20, maxRows = 96u << 20;
constexpr U magic = 0x31425047; // GPB1
constexpr U directory(size_t count) { return 8 + U(count) * 4; }
U little(const Byte* p) {
    return U(p[0]) | U(p[1]) << 8 | U(p[2]) << 16 | U(p[3]) << 24;
}
U big(const Byte* p) {
    return U(p[0]) << 24 | U(p[1]) << 16 | U(p[2]) << 8 | U(p[3]);
}
void put(Byte* p, U n) {
    for (U i = 0; i < 4; ++i) p[i] = Byte(n >> (8 * i));
}

struct Member {
    size_t slot;
    png::Image image;
    vector<png::Chunk> chunks;
    const Byte* frame = nullptr;
    U frameSize = 0;
    U pixels() const { return image.width * image.height * image.channels; }
    explicit Member(size_t i) : slot(i) {}
    bool parse(const Bytes& file, U offset) {
        png::File f(file);
        if (f.adam) return false;
        // Low-depth pixels are packed MSB-first in the original scanline.
        // Keep the unused low bits, and avoid palette or alpha conversion.
        const U w = f.depth < 8 ? f.row(f.width) : f.width;
        const U c = f.depth < 8 ? 1u : f.components();
        image = {offset, f.compressed, w, f.height, c};
        if (c < 3 && pixels() > (64u << 20)) return false;
        chunks = std::move(f.chunks);
        return true;
    }
    void collect(const Bytes& input, Bytes& packed) const {
        for (const auto& chunk : chunks) if (chunk.idat != UINT32_MAX) {
            const auto* data = input.data() + chunk.offset + 4;
            packed.insert(packed.end(), data, data + chunk.size);
        }
    }
    void skeleton(const Bytes& input, Bytes& out) const {
        U pos = 0;
        for (const auto& chunk : chunks) if (chunk.idat != UINT32_MAX) {
            out.insert(out.end(), input.data() + pos, input.data() + chunk.offset + 4);
            pos = chunk.offset + 4 + chunk.size;
        }
        out.insert(out.end(), input.data() + pos, input.data() + input.size());
    }
    void restore(const Byte* idat, Bytes& file) const {
        for (const auto& chunk : chunks) if (chunk.idat != UINT32_MAX)
            std::memcpy(file.data() + chunk.offset + 4, idat + image.offset + chunk.idat, chunk.size);
    }
};

// Reinsert bounded holes. Re-parse the resulting PNG with the common container
// parser before using any of its dimensions or device offsets.
Bytes expand(const Byte* src, U n, U original) {
    check(n >= 57 && n < original, "Invalid GPB1 PNG shell length");
    Bytes result(original);
    std::memcpy(result.data(), src, 8);
    U i = 8, pos = 8;
    while (i < n) {
        check(n - i >= 12 && original - pos >= 12, "Truncated GPB1 PNG chunk");
        const U bytes = big(src + i);
        check(bytes <= original - pos - 12, "GPB1 PNG chunk exceeds file");
        if (!std::memcmp(src + i + 4, "IDAT", 4)) {
            std::memcpy(result.data() + pos, src + i, 8);
            std::memcpy(result.data() + pos + 8 + bytes, src + i + 8, 4);
            i += 12;
        } else {
            check(bytes <= n - i - 12, "Truncated GPB1 ancillary data");
            std::memcpy(result.data() + pos, src + i, 12 + bytes);
            i += 12 + bytes;
        }
        pos += 12 + bytes;
    }
    check(pos == original, "GPB1 PNG length mismatch");
    return result;
}
} // namespace

vector<U> pngBatchLengths(const Byte* header, size_t available, size_t stored,
                          const vector<U>& expectedSizes) {
    check(!expectedSizes.empty() && expectedSizes.size() <= maxFiles &&
          available >= directory(expectedSizes.size()) && stored >= directory(expectedSizes.size()) &&
          little(header) == magic && little(header + 4) == expectedSizes.size(),
          "Invalid GPB1 directory");
    size_t original = 0, total = directory(expectedSizes.size());
    vector<U> lengths;
    for (size_t i = 0; i < expectedSizes.size(); ++i) {
        const U n = expectedSizes[i], length = little(header + 8 + i * 4);
        check(n && n <= maxInput - original && (!length || (length >= 8 && Wide(length) + 4 < n)),
              "Invalid GPB1 member length");
        original += n;
        total += length ? length : n;
        lengths.push_back(length);
    }
    check(total == stored && stored < original, "Inconsistent GPB1 length");
    return lengths;
}

bool PngBatches::encode(const vector<Bytes>& inputs, Bytes& encoded) {
    encoded.clear();
    check(!inputs.empty() && inputs.size() <= maxFiles, "Invalid PNG batch count");
    vector<Member> members;
    vector<png::Image> jobs;
    size_t original = 0;
    for (const auto& input : inputs) {
        check(!input.empty() && input.size() <= maxInput - original, "PNG inputs exceed 32 MiB");
        original += input.size();
    }
    members.reserve(inputs.size());
    jobs.reserve(inputs.size());
    idat.clear();
    idat.reserve(original);
    U rows = 0;
    // A replay recipe has a 32-byte header, a filter per row and at least
    // one 16-byte DEFLATE descriptor. Reject only provably unprofitable work.
    constexpr U minimum = 32 + 16;
    for (size_t i = 0; i < inputs.size(); ++i) {
        const auto& input = inputs[i];
        Member m(i);
        try {
            if (!m.parse(input, U(idat.size()))) continue;
        } catch (const Error&) {
            // An unrecognized container can still be archived as original bytes.
            continue;
        }
        const U cost = m.pixels() + m.image.height;
        if (cost > maxRows - rows || m.image.bytes <= 12 + 52 + minimum + m.image.height) continue;
        rows += cost;
        m.collect(input, idat);
        jobs.push_back(m.image);
        members.push_back(std::move(m));
    }
    if (jobs.empty()) return false;
    const auto source = payload.reserve(idat.size());
    ctx.upload(source, idat.data(), idat.size());
    const auto ready = pngCodec.prepare(source, U(idat.size()), jobs);
    check(ready.size() == jobs.size(), "Invalid PNG batch result");
    vector<U> keep(jobs.size());
    vector<Bytes> frames(jobs.size());
    size_t estimate = original + directory(inputs.size());
    for (size_t i = 0; i < jobs.size(); ++i) {
        const auto& j = jobs[i];
        const auto& s = ready[i];
        if (s.status) continue;
        check(Wide(s.pixelOffset) + members[i].pixels() <= rows, "Invalid PNG device slice");
        auto frame = codec.encodeRaster(pngCodec.pixels() + s.pixelOffset, j.width, j.height, j.channels);
        if (frame.size() + 12 + minimum + j.height >= j.bytes) continue;
        estimate -= j.bytes - 8 - minimum - j.height - frame.size();
        frames[i] = std::move(frame);
        keep[i] = 1;
    }
    if (estimate >= original) return false;
    const auto slices = pngCodec.finish(source, U(idat.size()), jobs, keep);
    check(slices.size() == jobs.size(), "Invalid PNG recipe count");
    U span = 0;
    estimate = original + directory(inputs.size());
    for (size_t i = 0; i < jobs.size(); ++i) {
        const auto& j = jobs[i];
        const auto& s = slices[i];
        if (!keep[i] || s.status || !s.recipeBytes || frames[i].size() + s.recipeBytes + 12 >= j.bytes) {
            keep[i] = 0;
            continue;
        }
        check(Wide(s.recipeOffset) + s.recipeBytes <= (512u << 20), "Invalid PNG recipe slice");
        estimate -= j.bytes - 8 - s.recipeBytes - frames[i].size();
        span = std::max(span, s.recipeOffset + s.recipeBytes);
    }
    if (estimate >= original) return false;
    // One transfer for a normal batch. If a discarded recipe was unusually
    // large, bound host scratch by downloading only the retained slices.
    recipes.clear();
    if (span <= maxInput) {
        recipes.resize(span);
        ctx.download(recipes.data(), pngCodec.recipes(), span);
    }
    encoded.reserve(estimate);
    encoded.resize(directory(inputs.size()));
    put(encoded.data(), magic);
    put(encoded.data() + 4, U(inputs.size()));
    size_t next = 0;
    for (size_t slot = 0; slot < inputs.size(); ++slot) {
        const auto& src = inputs[slot];
        const bool candidate = next < members.size() && members[next].slot == slot;
        const size_t i = next;
        if (candidate) ++next;
        if (!candidate || !keep[i]) {
            put(encoded.data() + 8 + slot * 4, 0);
            encoded.insert(encoded.end(), src.begin(), src.end());
            continue;
        }
        const auto& m = members[i];
        const auto& s = slices[i];
        const U shell = U(src.size()) - m.image.bytes;
        const size_t start = encoded.size();
        encoded.resize(start + 8);
        put(encoded.data() + start, shell);
        put(encoded.data() + start + 4, s.recipeBytes);
        m.skeleton(src, encoded);
        check(encoded.size() == start + shell + 8, "GPB1 shell assembly mismatch");
        encoded.resize(start + 8 + shell + s.recipeBytes);
        auto* dst = encoded.data() + start + 8 + shell;
        if (recipes.empty()) ctx.download(dst, pngCodec.recipes() + s.recipeOffset, s.recipeBytes);
        else std::memcpy(dst, recipes.data() + s.recipeOffset, s.recipeBytes);
        encoded.insert(encoded.end(), frames[i].begin(), frames[i].end());
        put(encoded.data() + 8 + slot * 4, U(encoded.size() - start));
    }
    check(encoded.size() == estimate, "GPB1 size mismatch");
    return true;
}

vector<Bytes> PngBatches::decode(const Bytes& encoded, const vector<U>& expectedSizes) {
    const auto lengths = pngBatchLengths(encoded.data(), encoded.size(), encoded.size(), expectedSizes);
    size_t pos = directory(expectedSizes.size());
    vector<Bytes> result(lengths.size());
    vector<Member> members;
    vector<png::Image> jobs;
    vector<png::Slice> slices;
    recipes.clear();
    U pixelBytes = 0, idatBytes = 0, rows = 0;
    for (size_t i = 0; i < lengths.size(); ++i) {
        const auto* src = encoded.data() + pos;
        const U n = lengths[i];
        if (!n) {
            result[i].assign(src, src + expectedSizes[i]);
            pos += expectedSizes[i];
            continue;
        }
        const U shell = little(src), recipe = little(src + 4);
        check(recipe && shell <= n - 8 && recipe <= n - 8 - shell &&
              n - 8 - shell - recipe >= 52, "Invalid GPB1 recipe layout");
        result[i] = expand(src + 8, shell, expectedSizes[i]);
        Member m(i);
        check(m.parse(result[i], idatBytes) && m.image.bytes == expectedSizes[i] - shell,
              "Invalid GPB1 image geometry");
        const U cost = m.pixels() + m.image.height;
        check(cost <= maxRows - rows, "GPB1 exceeds the decoded-row budget");
        rows += cost;
        m.frame = src + 8 + shell + recipe;
        m.frameSize = n - 8 - shell - recipe;
        check(little(m.frame + 8) == m.pixels(), "GPB1 pixel length mismatch");
        slices.push_back({0, pixelBytes, U(recipes.size()), recipe});
        jobs.push_back(m.image);
        pixelBytes += m.pixels();
        idatBytes += m.image.bytes;
        recipes.insert(recipes.end(), src + 8 + shell, m.frame);
        members.push_back(std::move(m));
        pos += n;
    }
    check(pos == encoded.size() && !members.empty(), "Invalid GPB1 member count");
    canvas.reserve(pixelBytes);
    ctx.upload(payload.reserve(recipes.size()), recipes.data(), recipes.size());
    for (size_t i = 0; i < members.size(); ++i) {
        const auto& m = members[i];
        const auto& j = jobs[i];
        codec.decodeRaster(m.frame, m.frameSize, canvas.data() + slices[i].pixelOffset,
                           j.width, j.height, j.channels);
    }
    const auto status = pngCodec.decode(canvas.data(), pixelBytes, payload.data(), U(recipes.size()),
                                        jobs, slices);
    check(status.size() == jobs.size() && std::all_of(status.begin(), status.end(),
          [](U code) { return code == 0; }), "GPB1 IDAT replay failed");
    idat.resize(idatBytes);
    ctx.download(idat.data(), pngCodec.idat(), idat.size());
    for (auto& m : members) m.restore(idat.data(), result[m.slot]);
    return result;
}
} // namespace mica::cuda
