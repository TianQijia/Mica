// GPB1 preserves the PNG shell (including original chunk sizes, order and
// CRCs). Only IDAT data bytes are replaced. GPU rasters stay on device. CPU rasters stay in host memory.
#include "gpb1.hpp"
#include "png_archive_policy.hpp"
#include "mpr1.hpp"
#include "png.hpp"
#ifdef MICA_GSC_CPU
#include "../../../cpu/gsc/mpr1.hpp"
#endif

namespace mica::gsc {
namespace {
using std::vector;
constexpr U maxFiles = 512, maxInput = 32u << 20, maxRows = 96u << 20;
constexpr U magic = 0x31425047; // GPB1
constexpr U directory(size_t count) { return 8 + U(count) * 4; }
U little(const Byte* p) {
    return U(p[0]) | U(p[1]) << 8 | U(p[2]) << 16 | U(p[3]) << 24;
}
void put(Byte* p, U n) {
    for (U i = 0; i < 4; ++i) p[i] = Byte(n >> (8 * i));
}

template<class Fn>
auto submit(const ReadOptions* task, Codec& codec, Phase phase, Wide bytes, Fn work) {
    if (task) return task->tracked(codec.backend(),phase,bytes,work);
    return work();
}

// Encoder scheduling only. Both readers accept every GSC1 mode and MPR1
// model, independently of the policy used to create the archive.
struct ReplayPolicy {
    U smallKiB, minDensity, minSaving;
    bool fit, pipeline;
    bool preferBytes(Wide bytes, U rows, bool fast) const {
        // Retain even tiny stored streams as candidates. In the default
        // preset, large IDATs can also justify an actual size measurement.
        if (!fast && bytes >= (2u << 20)) return false;
        return bytes < rows && (bytes <= smallKiB * 1024 || bytes * 100 < Wide(rows) * minDensity);
    }
};
constexpr ReplayPolicy policy(bool fast, [[maybe_unused]] bool longestSearch = false) {
#ifdef MICA_METAL
    // FLEVEL 3 uses the longer MPR1 search. Avoid speculative work on
    // compact inputs, and require higher measured savings in fast mode.
    if (fast) return {160, longestSearch ? 30u : 22u, longestSearch ? 8u : 5u, true, true};
    return {128, longestSearch ? 25u : 22u, 5, true, true};
#else
    return fast ? ReplayPolicy{128, 20, 5, false, true} : ReplayPolicy{0, 0, 0, false, false};
#endif
}

struct Member {
    size_t slot;
    png::Image image;
    vector<png::Chunk> chunks;
    const Byte* shell = nullptr;
    const Byte* frame = nullptr;
    U frameSize = 0, recipeBytes = 0;
    ReplayPolicy selection{};
    bool fitArchive = false;

    void selectPolicy(bool fast, const Bytes& src) {
        bool longest = false;
        // The zlib FLG byte can lie in a different chunk than CMF.
        for (const auto& chunk : chunks) {
            if (chunk.idat < 2 && chunk.size > 1 - chunk.idat) {
                longest = (src[chunk.offset + 4 + (1 - chunk.idat)] >> 6) == 3;
                break;
            }
        }
        selection = policy(fast, longest);
        fitArchive = png::fitArchiveRaster(image.channels,image.bytes,pixels(),fast,longest);
        // The final saving must still be >=2% of the raster and >=4% of IDAT.
        if(fitArchive)selection={128,8,2,true,true};
    }
    U pixels() const { return image.width * image.height * image.channels; }
    bool worthReplay(U saving) const {
        // Require a gain proportional to both the decoded raster and
        // twice the size of the compressed data that must be recreated.
        const U minimum = selection.minSaving;
        return Wide(saving) * 100 >= Wide(pixels()) * minimum &&
               Wide(saving) * 50 >= Wide(image.bytes) * minimum;
    }
    bool fit() const {
        if (fitArchive) return true;
        return selection.fit && image.channels >= 3 && image.bytes >= (128u << 10) &&
               image.bytes < pixels() && Wide(image.bytes) * 10 >= Wide(pixels()) * 3;
    }
    explicit Member(size_t i) : slot(i) {}
    bool parse(png::File f, U offset) {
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
};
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

bool PngBatches::fastByteBatch(Wide bytes, U rows) {
    // Before reading IDAT we only know an upper bound on its size.
    return policy(true).preferBytes(bytes, rows, true);
}

bool PngBatches::pipeline(bool fast) { return policy(fast).pipeline; }

void PngBatches::release() {
#ifdef MICA_GSC_DEVICE
    if (gpu) {
#ifdef MICA_METAL
        gpu->ctx.discard();
#endif
        gpu->pngCodec.release();
        gpu->payload.reset();
        gpu->canvas.reset();
    }
#endif
    codec.releaseScratch();
}

void PngBatches::makeRoom(size_t required) {
    if (required>=codec.limit()-codec.deviceBytes()) release();
}

bool PngBatches::encode(const vector<Bytes>& inputs, Bytes& encoded,const Checkpoint& checkpoint) {
    // Old buffers may have been sized for a very different image. Retry
    // from a clean slate only for our allocation limit. A failed GPU call
    // must still abort the operation. The last resort is ordinary GPU bytes.
    for (int attempt = 0; attempt < 2; ++attempt) {
        try { return tryEncode(inputs, encoded,checkpoint); }
        catch (const BudgetError&) { release(); }
    }
    encoded.clear();
    return false;
}

bool PngBatches::tryEncode(const vector<Bytes>& inputs, Bytes& encoded,const Checkpoint& checkpoint) {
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
    // one 16-byte DEFLATE descriptor. Check this lower bound before applying
    // the performance heuristics for the requested preset.
    constexpr U minimum = 32 + 16;
    for (size_t i = 0; i < inputs.size(); ++i) {
        const auto& input = inputs[i];
        Member m(i);
        try {
            if (!m.parse(png::File(input), U(idat.size()))) continue;
        } catch (const Error&) {
            // An unrecognized container can still be archived as original bytes.
            continue;
        }
        const U cost = m.pixels() + m.image.height;
        if (cost > maxRows - rows || m.image.bytes <= 12 + 52 + minimum + m.image.height) continue;
        // Packed indices and grayscale use the byte codec directly. Avoid
        // a second pass on already compressed data in fast mode.
        if (codec.onCpu()) m.selection={0,0,0,!fast,true};
        else m.selectPolicy(fast, input);
        if (m.selection.preferBytes(m.image.bytes, cost, fast) ||
            (fast && m.image.channels < 3 && m.image.bytes < cost)) continue;
        rows += cost;
        m.collect(input, idat);
        jobs.push_back(m.image);
        members.push_back(std::move(m));
    }
    if (jobs.empty()) return false;
    vector<U> keep(jobs.size());
    vector<Bytes> frames(jobs.size());
    vector<png::Slice> slices(jobs.size());
    recipes.clear();
#ifdef MICA_GSC_CPU
    if (codec.onCpu()) {
        submit(task,codec,Phase::encoding,idat.size(),[&] {
            for (size_t i=0;i<jobs.size();++i) {
                if (task) task->checkpoint();
                const auto& j=jobs[i];
                check(Wide(j.offset)+j.bytes<=idat.size(),"Invalid GPB1 input slice");
                Bytes stream(idat.begin()+j.offset,idat.begin()+j.offset+j.bytes);
                auto& member=members[i];
                const U flevel=stream[1]>>6;
                const bool fitted=png::fitArchiveRaster(j.channels,j.bytes,member.pixels(),fast,flevel==3);
                Bytes frame;
                bool started=false;
                auto encodeFrame=[&](const Bytes& pixels) {
                    if (task) task->checkpoint();
                    check(pixels.size()==member.pixels(),"Invalid CPU PNG spatial raster");
                    frame=j.channels<3 ? codec.encodeBytes(pixels.data(),pixels.size()) :
                        codec.encodeImage(pixels.data(),j.width,j.height,j.channels,0,
                                          fast?Preset::fast:Preset::normal).copy();
                    if (checkpoint) checkpoint(member.slot,Encoded::frame,1);
                    if (task) task->checkpoint();
                };
                // Measure the frame before prediction only when its size can
                // affect search depth. Keep the frame for final assembly.
                cpu::mpr1::DepthHint hint;
                if (flevel==2 && png::replayHint(fitted,j.bytes,member.pixels(),0)>1) {
                    hint=[&](const Bytes& pixels) {
                        started=true;
                        if (checkpoint) checkpoint(member.slot,Encoded::pixels,1);
                        encodeFrame(pixels);
                        return png::replayHint(fitted,j.bytes,member.pixels(),U(frame.size()));
                    };
                }
                cpu::mpr1::Capture captured;
                try { captured=cpu::mpr1::capture(stream,j.width,j.height,j.channels,hint); }
                catch (const Error&) {
                    // Opaque input is allowed, but never hide an encoding or callback failure.
                    if (started) throw;
                    continue;
                }
                if (!started && checkpoint) checkpoint(member.slot,Encoded::pixels,1);
                const auto& replay=captured.recipe;
                if (replay.empty() || replay.size()+52+12>=j.bytes) continue;
                if (!started) encodeFrame(captured.pixels);
                if (frame.size()+replay.size()+12>=j.bytes) continue;
                slices[i]={0,0,U(recipes.size()),U(replay.size())};
                recipes.insert(recipes.end(),replay.begin(),replay.end());
                frames[i]=std::move(frame);
                keep[i]=1;
            }
        });
    }
#endif
#ifdef MICA_GSC_DEVICE
    if (gpu) {
        auto& ctx = gpu->ctx;
        auto& pngCodec = gpu->pngCodec;
        const auto source = gpu->payload.reserve(idat.size());
        ctx.upload(source, idat.data(), idat.size());
        const bool useful = submit(task,codec,Phase::encoding,idat.size(),[&] {
            png::InflateProgress progress;
            if (task || checkpoint) progress=[&](size_t i,U bits,Wide total) {
                if (task) task->checkpoint();
                if (checkpoint && bits<=total)
                    checkpoint(members.at(i).slot,Encoded::inflating,double(bits)/total);
            };
            const auto ready = pngCodec.prepare(source,U(idat.size()),jobs,progress);
            check(ready.size() == jobs.size(), "Invalid PNG batch result");
            if (checkpoint) for (size_t i=0;i<ready.size();++i)
                if (!ready[i].status) checkpoint(members[i].slot,Encoded::pixels,1);
            size_t potentialSize = original + directory(inputs.size());
            for (size_t i = 0; i < jobs.size(); ++i) {
                if (task) task->checkpoint();
                const auto& j = jobs[i];
                const auto& s = ready[i];
                if (s.status) continue;
                check(Wide(s.pixelOffset) + members[i].pixels() <= rows, "Invalid PNG device slice");
                auto frame = codec.encodeRaster(pngCodec.pixels() + s.pixelOffset, j.width, j.height,
                                                j.channels, members[i].fit());
                if (checkpoint) checkpoint(members[i].slot,Encoded::frame,1);
                if (frame.size() + 12 + minimum + j.height >= j.bytes) continue;
                // An optimistic test avoids computing recipes that cannot qualify.
                const U potential = j.bytes - U(frame.size()) - 12 - minimum - j.height;
                if (!members[i].worthReplay(potential)) continue;
                potentialSize -= j.bytes - 8 - minimum - j.height - frame.size();
                frames[i] = std::move(frame);
                keep[i] = png::replayHint(members[i].fitArchive, j.bytes,
                                          members[i].pixels(), U(frames[i].size()));
            }
            if (potentialSize >= original) return false;
            if (ctx.allocated > ctx.limit - ctx.limit / 4) codec.releaseScratch();
            slices = pngCodec.finish(source, U(idat.size()), jobs, keep);
            check(slices.size() == jobs.size(), "Invalid PNG recipe count");
            return true;
        });
        if (!useful) return false;
    }
#endif
    U span = 0;
    size_t estimate = original + directory(inputs.size());
    for (size_t i = 0; i < jobs.size(); ++i) {
        const auto& j = jobs[i];
        const auto& s = slices[i];
        if (!keep[i] || s.status || !s.recipeBytes || frames[i].size() + s.recipeBytes + 12 >= j.bytes) {
            keep[i] = 0;
            continue;
        }
        const U saving = j.bytes - U(frames[i].size()) - s.recipeBytes - 12;
        if (!members[i].worthReplay(saving)) {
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
#ifdef MICA_GSC_DEVICE
    if (gpu && span<=maxInput) {
        recipes.resize(span);
        gpu->ctx.download(recipes.data(),gpu->pngCodec.recipes(),span);
    }
#else
    (void)span;
#endif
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
#ifdef MICA_GSC_DEVICE
        if (gpu && recipes.empty()) gpu->ctx.download(dst,gpu->pngCodec.recipes()+s.recipeOffset,s.recipeBytes);
        else
#endif
        {
            check(Wide(s.recipeOffset)+s.recipeBytes<=recipes.size(),"Invalid GPB1 recipe slice");
            std::memcpy(dst,recipes.data()+s.recipeOffset,s.recipeBytes);
        }
        encoded.insert(encoded.end(), frames[i].begin(), frames[i].end());
        put(encoded.data() + 8 + slot * 4, U(encoded.size() - start));
    }
    check(encoded.size() == estimate, "GPB1 size mismatch");
    return true;
}

struct PngBatches::Request {
    const vector<bool>& selected;
    const ReadOptions& options;
    vector<Preview>& results;
    Wide bytes = 0;
    void reserve(U size) {
        bytes += size;
        options.requireBytes(bytes);
        options.checkpoint();
    }
};

vector<Preview> PngBatches::preview(View encoded, const vector<U>& expectedSizes,
                                    const vector<bool>& selected, const ReadOptions& options) {
    options.checkpoint();
    check(encoded.data && selected.size() == expectedSizes.size() && selected.size() <= maxFiles,
          "Invalid GPB1 preview selection");
    vector<Preview> results(selected.size());
    Request request{selected, options, results};
    auto originals = restore(encoded, expectedSizes, &request);
    for (size_t i = 0; i < selected.size(); ++i) {
        if (!selected[i] || results[i].pixels()) continue;
        check(originals[i].size() == expectedSizes[i], "Incomplete GPB1 original");
        results[i].data = std::move(originals[i]);
    }
    options.checkpoint();
    return results;
}

vector<Bytes> PngBatches::decode(const Bytes& encoded, const vector<U>& expectedSizes,
                                 vector<OriginalDigest>* digests) {
    if (digests) digests->clear();
    return restore({encoded.data(), encoded.size()}, expectedSizes, nullptr, digests);
}

vector<Bytes> PngBatches::restore(View encoded, const vector<U>& expectedSizes, Request* request,
                                  [[maybe_unused]] vector<OriginalDigest>* digests) {
    const auto* work = request ? &request->options : task;
    const auto lengths = pngBatchLengths(encoded.data, encoded.size, encoded.size, expectedSizes);
    size_t pos = directory(expectedSizes.size());
    vector<Bytes> result(lengths.size());
    vector<Member> members;
    U rows = 0;
    for (size_t i = 0; i < lengths.size(); ++i) {
        const auto* src = encoded.data + pos;
        const U n = lengths[i];
        pos += n ? n : expectedSizes[i];
        if (request && !request->selected[i]) continue;
        if (!n) {
            if (request) request->reserve(expectedSizes[i]);
            result[i].assign(src, src + expectedSizes[i]);
            continue;
        }
        const U shell = little(src), recipe = little(src + 4);
        check(recipe && shell <= n - 8 && recipe <= n - 8 - shell &&
              n - 8 - shell - recipe >= 52, "Invalid GPB1 recipe layout");
        Member m(i);
        m.shell = src + 8;
        png::File image(m.shell, shell, png::File::Layout::shell);
        // Keep orientation and colour management with the native decoder.
        const bool rgb = image.components() >= 3 && !image.trns && (!request ||
            std::none_of(image.chunks.begin(),image.chunks.end(),[&](const auto& chunk) {
                const auto* tag=m.shell+chunk.offset;
                return pngmeta::tag(tag,"eXIf") || pngmeta::tag(tag,"iCCP") ||
                       pngmeta::tag(tag,"gAMA") || pngmeta::tag(tag,"cHRM") || pngmeta::tag(tag,"cICP");
            }));
        check(m.parse(std::move(image), 0) &&
              m.image.bytes == expectedSizes[i] - shell,
              "Invalid GPB1 image geometry");
        const U cost = m.pixels() + m.image.height;
        check(cost <= maxRows - rows, "GPB1 exceeds the decoded-row budget");
        rows += cost;
        m.frame = src + 8 + shell + recipe;
        m.frameSize = n - 8 - shell - recipe;
        m.recipeBytes = recipe;
        check(little(m.frame + 8) == m.pixels(), "GPB1 pixel length mismatch");
        // RGB(A)8 can be presented directly. Indexed, grayscale and tRNS
        // originals need palette/alpha conversion by the platform decoder.
        if (request && rgb) {
            request->reserve(m.pixels());
            const auto& j = m.image;
            const auto f = Frame::read(m.frame,m.frameSize);
            check(f.width == j.width && f.height == j.height && f.channels == j.channels &&
                  f.stride == j.width*j.channels, "Invalid GPB1 preview geometry");
            const auto* r = m.frame - recipe;
            check(recipe >= 48 + j.height && little(r) == 0x3152504d &&
                  little(r+4) == j.bytes && little(r+8) == cost && little(r+12) &&
                  little(r+12) <= (recipe-32-j.height)/16, "Invalid GPB1 replay header");
            for (const auto& c : m.chunks) if (c.idat == UINT32_MAX) {
                const auto* p = m.shell + c.offset;
                check(pngmeta::crc(p,c.size+4) == pngmeta::big(p+c.size+4),
                      "Invalid GPB1 shell checksum");
            }
            makeRoom(m.pixels());
            auto pixels = submit(work,codec,Phase::decoding,m.frameSize,[&] {
                return codec.decode(m.frame,m.frameSize);
            });
            check(pixels.size() == m.pixels(), "Invalid GPB1 preview length");
            request->results[i] = {std::move(pixels), j.width, j.height, j.channels, f.stride, false};
            continue;
        }
        if (request) request->reserve(expectedSizes[i]);
        members.push_back(std::move(m));
    }
    check(pos == encoded.size && (request || !members.empty()), "Invalid GPB1 member count");
    if (members.empty()) return result;

#ifdef MICA_GSC_CPU
    if (codec.onCpu()) {
        for (const auto& m:members) {
            if (request) request->options.checkpoint();
            auto f=Frame::read(m.frame,m.frameSize);
            const auto& j=m.image;
            check(j.channels<3 ? f.mode==Frame::bytes :
                  f.width==j.width && f.height==j.height && f.channels==j.channels &&
                  f.stride==j.width*j.channels,"Invalid GSC1 archive raster geometry");
            auto idatBytes=submit(work,codec,Phase::decoding,m.frameSize+m.recipeBytes,[&] {
                auto pixels=codec.decode(m.frame,m.frameSize);
                return cpu::mpr1::decode(pixels,j.width,j.height,j.channels,
                                         Bytes(m.frame-m.recipeBytes,m.frame),j.bytes);
            });
            const U shell=expectedSizes[m.slot]-j.bytes;
            check(idatBytes.size()==j.bytes,"MPR1 replay has invalid length");
            auto& out=result[m.slot];
            out.reserve(expectedSizes[m.slot]);
            U offset=0;
            for (const auto& c:m.chunks) if (c.idat!=UINT32_MAX) {
                const U start=c.offset+4;
                check(offset<=start && start<=shell && Wide(c.idat)+c.size<=idatBytes.size(),
                      "Invalid GPB1 PNG chunk range");
                out.insert(out.end(),m.shell+offset,m.shell+start);
                out.insert(out.end(),idatBytes.begin()+c.idat,idatBytes.begin()+c.idat+c.size);
                offset=start;
            }
            out.insert(out.end(),m.shell+offset,m.shell+shell);
            check(out.size()==expectedSizes[m.slot],"Invalid GPB1 restored PNG size");
        }
        return result;
    }
#endif
#ifdef MICA_GSC_DEVICE
    auto& ctx=gpu->ctx;
    auto& pngCodec=gpu->pngCodec;
    auto& payload=gpu->payload;
    auto& canvas=gpu->canvas;
    U residentBytes = 0;
    // A wire batch can come from a larger GPU. Every retained PNG is
    // independently replayable, so give each working set its own compact
    // pixel, recipe and IDAT offsets without changing any frame on disk.
    auto replay = [&](size_t first, size_t last, bool compact) {
        if (compact) release();
        vector<png::Image> jobs;
        vector<png::Slice> slices;
        jobs.reserve(last - first);
        slices.reserve(last - first);
        recipes.clear();
        U pixels = 0, compressed = 0, frameBytes = 0;
        for (size_t i = first; i < last; ++i) {
            const auto& m = members[i];
            auto image = m.image;
            image.offset = compressed;
            jobs.push_back(image);
            slices.push_back({0, pixels, U(recipes.size()), m.recipeBytes});
            recipes.insert(recipes.end(), m.frame - m.recipeBytes, m.frame);
            pixels += m.pixels();
            compressed += image.bytes;
            frameBytes += m.frameSize;
        }
        canvas.reserve(pixels);
        vector<Codec::Raster> rasters;
        rasters.reserve(jobs.size());
        for (size_t i = 0; i < jobs.size(); ++i) {
            const auto& m = members[first + i];
            const auto& j = jobs[i];
            rasters.push_back({{m.frame, m.frameSize}, canvas.data() + slices[i].pixelOffset,
                               j.width, j.height, j.channels});
        }
        submit(work,codec,Phase::decoding,frameBytes+recipes.size(),[&] {
            codec.decodeRasters(rasters);
            if (compact) codec.releaseScratch();
            ctx.upload(payload.reserve(recipes.size()), recipes.data(), recipes.size());
            const auto status = pngCodec.decode(canvas.data(), pixels, payload.data(), U(recipes.size()),
                                                jobs, slices);
            check(status.size() == jobs.size() && std::all_of(status.begin(), status.end(),
                  [](U code) { return code == 0; }), "GPB1 IDAT replay failed");
        });
        // The host validates the shell and supplies disjoint copy ranges.
        // The device assembles whole originals, including ancillary chunks,
        // split IDATs, empty chunks and their original checksums.
        using mica_png::Span;
        const auto* base = members[first].shell;
        const auto& tail = members[last-1];
        const size_t span = tail.frame - tail.recipeBytes - base;
        auto src = payload.reserve(span);
        ctx.upload(src, base, span);
        U bytes = 0;
        for (size_t i = first; i < last; ++i) bytes += expectedSizes[members[i].slot];
        auto dst = canvas.reserve(bytes);
        Buffer ranges{ctx};
        vector<Span> parts;
        auto flush = [&] {
            if (parts.empty()) return;
            const size_t size = parts.size() * sizeof(Span);
            ctx.upload(ranges.reserve(size), parts.data(), size);
            ctx.run("gsc_png_assemble", U(parts.size()), 128, src, pngCodec.idat(), ranges.data(), dst);
            parts.clear();
        };
        U output = 0;
        auto append = [&](U offset, U n, U stream) {
            while (n) {
                const U length = std::min(n, 16384u);
                parts.push_back({offset, output, length, stream});
                if (parts.size() == 65536) flush();
                offset += length;
                output += length;
                n -= length;
            }
        };
        for (size_t i = first; i < last; ++i) {
            const auto& m = members[i];
            const U offset = U(m.shell - base);
            U pos = 0;
            for (const auto& chunk : m.chunks) if (chunk.idat != UINT32_MAX && chunk.size) {
                const U start = chunk.offset + 4;
                append(offset + pos, start - pos, 0);
                append(jobs[i-first].offset + chunk.idat, chunk.size, 1);
                pos = start;
            }
            append(offset + pos, expectedSizes[m.slot] - m.image.bytes - pos, 0);
        }
        check(output == bytes, "GPB1 output range mismatch");
        flush();
        U pos = 0;
        for (size_t i = first; i < last; ++i) {
            const auto slot = members[i].slot;
            result[slot].resize(expectedSizes[slot]);
            ctx.download(result[slot].data(), dst + pos, result[slot].size());
            pos += expectedSizes[slot];
        }
        // Raw members never entered members[]. A split replay reuses canvas
        // for each subrange, so no subrange can qualify as the whole batch.
        if (!request && first == 0 && last == expectedSizes.size()) residentBytes = bytes;
    };
    auto bounded = [&](auto&& self, size_t first, size_t last, bool compact) -> void {
        try { replay(first, last, compact); }
        catch (const BudgetError&) {
            release();
            if (last - first == 1) {
                if (compact) throw BudgetError("Insufficient GPU memory to replay one GPB1 image");
                self(self, first, last, true);
            } else {
                const size_t mid = first + (last - first) / 2;
                self(self, first, mid, true);
                self(self, mid, last, true);
            }
        }
    };
    for (size_t first = 0; first < members.size();) {
        if (request) request->options.checkpoint();
        // Estimate predictor and row scratch, two compressed streams and
        // per-image tables. A single large image may use the smaller replay
        // workspace in the PNG codec. The actual allocation limit is final.
        size_t end = first;
        Wide working = 8u << 20;
        for (; end < members.size(); ++end) {
            const auto& m = members[end];
            const Wide cost = 12ull * (m.pixels() + m.image.height) +
                              2ull * m.image.bytes + (40u << 10);
            if (end > first && working + cost > ctx.limit) break;
            working += cost;
        }
        bounded(bounded, first, end, working > ctx.limit / 2);
        first = end;
    }
    // Hash only after all replay retries and downloads have succeeded. The
    // original bytes are still in canvas. Digest errors must not retry replay.
    if (digests && task && residentBytes && !codec.onCpu() &&
        deviceDigestCandidate(*task,expectedSizes.size(),
                              *std::max_element(expectedSizes.begin(),expectedSizes.end()),residentBytes,true)) {
        vector<std::array<U,2>> spans;
        spans.reserve(expectedSizes.size());
        U offset = 0;
        for (U size : expectedSizes) {
            check(size <= residentBytes-offset,"Invalid GPB1 digest range");
            spans.push_back({offset,size});
            offset += size;
        }
        check(offset == residentBytes,"Incomplete GPB1 digest coverage");
        // The span and digest buffers each fit one 64 KiB allocation
        // page for all 512 members. Keep the assembled canvas intact.
        if (ctx.limit - ctx.allocated < (128u << 10)) {
            pngCodec.release();
            payload.reset();
            codec.releaseScratch();
        }
        auto hashes = deviceDigests(codec,canvas.data(),residentBytes,spans,*task);
        check(hashes.size() == spans.size(),"Incomplete GPB1 device digests");
        *digests = std::move(hashes);
    }
#endif
    return result;
}
} // namespace mica::gsc
