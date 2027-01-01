#if defined(MICA_METAL) || defined(MICA_CUDA)
#include "mpr1.hpp"
#include "../runtime/inflate_pages.hpp"
#include <array>
#include <chrono>
#include <cstdio>

namespace mica::gsc::png {
namespace {
constexpr U maxInput = 512u << 20;
constexpr U pending = 0xffffffffu;
constexpr U pageWords = 516;
using mica_png::Job;
using mica_png::Plane;
using mica_png::Status;
// Allocate a few owned buffers, reusing their pages across a whole batch.
struct Pool {
    size_t bytes = 0;
    size_t add(size_t n) {
        auto at = bytes;
        bytes = (bytes + n + 15) & ~size_t(15);
        return at;
    }
};
void disjoint(std::vector<std::pair<U, U>>& ranges) {
    std::sort(ranges.begin(), ranges.end());
    for (size_t i = 1; i < ranges.size(); ++i)
        check(ranges[i - 1].second <= ranges[i].first, "Overlapping GPU PNG ranges");
}
struct Layout {
    enum Mode { capture, reuse, pixelsOnly };
    U count = 0, total = 0, raw = 0, pixels = 0, rows = 0, blocks = 0;
    std::vector<Job> work;
    std::vector<Plane> planes;
    std::vector<Slice> slices;
    std::vector<Status> report;
    Device jobs, formats, status, index, counters, filters, sums;
    Layout(Context& ctx, Buffer& descriptors, const std::vector<Image>& requested, U span, Mode mode = capture) {
        check(!requested.empty() && requested.size() <= 65536 && span <= maxInput,
              "Invalid GPU PNG batch");
        count = U(requested.size());
        work.reserve(count);
        planes.reserve(count);
        report.resize(count);
        std::vector<std::pair<U, U>> ranges;
        const bool pixelRead = mode == pixelsOnly;
        for (auto& j : requested) {
            check(j.width && j.height && j.width <= 32768 && j.height <= 32768 &&
                  j.width * j.height <= (1u << 28) && j.channels >= 1 && j.channels <= 4 &&
                  j.bytes >= 8 && j.offset <= span && j.bytes <= span - j.offset,
                  "Invalid GPU PNG image size or IDAT range");
            U end = j.offset + j.bytes;
            total = std::max(total, end);
            ranges.emplace_back(j.offset, end);
            U size = j.width * j.height * j.channels;
            check(Wide(raw) + size + j.height <= 0x40008000u, "GPU PNG batch is too large");
            const U cap = 64 + j.bytes / 512 + (size + j.height) / 512;
            work.push_back({j.offset, j.bytes, raw, size + j.height,
                            pixelRead ? U(work.size()) : blocks, pixelRead ? 1u : cap});
            planes.push_back({raw, pixels, rows, j.width, j.height, j.channels});
            slices.push_back({0, pixels, 0, 0});
            pixels += size;
            rows += j.height;
            raw += size + j.height;
            blocks += cap;
        }
        disjoint(ranges);
        Pool p;
        jobs = p.add(sizeof(Job) * count);
        formats = p.add(sizeof(Plane) * count);
        status = p.add(16ull * count);
        sums = p.add(16ull * count);
        counters = p.add(32);
        index = p.add(sizeof(mica_png::Block) * (pixelRead ? count : blocks));
        filters = p.add(rows);
        auto base = descriptors.reserve(p.bytes);
        jobs += base;
        formats += base;
        status += base;
        sums += base;
        counters += base;
        index += base;
        filters += base;
        if (mode == reuse) return;
        ctx.upload(jobs, work.data(), sizeof(Job) * count);
        ctx.upload(formats, planes.data(), sizeof(Plane) * count);
        ctx.zero(status, 32ull * count);
        ctx.zero(counters, 32);
    }
};

void inflate(Context& ctx, Layout& b, Buffer& scratch, size_t& scratchBytes,
             Device input, Device out, Device tokens, const InflateProgress& progress) {
    using Clock=std::chrono::steady_clock;
    auto start=Clock::now();
    auto since=[&] {
        const auto now=Clock::now();
        const auto elapsed=std::chrono::duration_cast<std::chrono::microseconds>(now-start);
        start=now;
        return static_cast<long long>(elapsed.count());
    };
    long long scan=0,validate=0,chain=0,resolve=0;
    U rounds=0;
    const U maxCandidates = 100 + b.count * 8 + b.total / 32;
    U maxPages = 128 + b.count * 32 + b.total / 256;
    Pool arena;
    const auto hitOff = arena.add(8ull * maxCandidates);
    const auto acceptedOff = arena.add(8ull * b.blocks);
    const auto nodesOff = arena.add(32ull * b.blocks);
    const auto bucketSize = 4ull * (b.total / 256 + 1);
    const auto linkSize = 4ull * b.raw;
    if (tokens) {
        auto fixed = arena;
        fixed.add(bucketSize);
        fixed.add(linkSize);
        const size_t available = ctx.limit - ctx.allocated + scratchBytes;
        maxPages=inflatePages(maxPages,b.total,b.raw,4*pageWords,fixed.bytes,available);
    }
    const auto pagesOff = arena.add(4ull * pageWords * maxPages);
    const auto bucketOff = arena.add(bucketSize);
    const auto linksOff = arena.add(linkSize);
    std::array<U, 8> counts{};
    bool direct = true;
    if (b.total > 4096 && arena.bytes <= ctx.limit - ctx.allocated + scratchBytes) {
        Device base = scratch.reserve(arena.bytes);
        scratchBytes = std::max(scratchBytes, arena.bytes);
        auto hits = base + hitOff, accepted = base + acceptedOff, nodes = base + nodesOff;
        auto pages = base + pagesOff, buckets = base + bucketOff, links = base + linksOff;
        ctx.fill(buckets, 255, bucketSize);
        ctx.run("mica_png_scan", b.count * 128, 256, input, b.jobs, hits, b.counters, maxCandidates, b.count);
        ctx.download(counts.data(), b.counters, 4);
        scan=since();
        const U candidates = std::min(counts[0], maxCandidates);
        const U lanes = Context::candidatesPerGroup;
        ctx.run("mica_png_validate", (candidates + lanes - 1) / lanes, 32,
                input, b.jobs, hits, accepted, b.counters, maxCandidates, b.blocks);
        ctx.download(counts.data() + 1, b.counters + 4, 4);
        validate=since();
        const U active=std::min(counts[1], b.blocks);
#ifdef MICA_METAL
        if (active>=64 && 2304ull*active<=4ull*b.raw) {
            ctx.run("mica_png_tables",active,32,input,b.jobs,accepted,links);
            ctx.run("mica_png_fastparse",(active+31)/32,32,input,b.jobs,accepted,nodes,pages,buckets,
                    b.counters,links,active,maxPages);
        }
#endif
        ctx.run("mica_png_parse", active, 32,
                input, b.jobs, accepted, nodes, pages, buckets, b.counters, b.blocks, maxPages);
        ctx.run("mica_png_chain", b.count, 32, input, b.jobs, nodes, buckets, b.counters,
                tokens ? b.index : Device(0), b.status, b.count);
        ctx.download(counts.data() + 2, b.counters + 8, 12);
        chain=since();
        ctx.run("mica_png_expand", std::min(counts[2], maxPages), 32,
                input, b.jobs, nodes, pages, links, tokens, b.status, b.counters, maxPages);
        for (U round = 0; ; ++round) {
            check(round < 11, "GPU PNG reference resolution did not converge");
            ctx.zero(b.counters + 20, 4);
            ctx.run("mica_png_resolve", b.count * 128, 256, b.jobs, links, round, out, b.status, b.counters, b.count);
            ctx.download(counts.data() + 5, b.counters + 20, 4);
            if (!counts[5]) break;
        }
        resolve=since();
        ctx.run("mica_png_sums", b.count * 64, 256, b.jobs, out, Device(0), b.status,
                U(0xfffffff0u), b.sums, b.count);
        ctx.run("mica_png_check", (b.count + 255) / 256, 256, input, b.jobs, b.sums, b.status, b.count);
        direct = counts[4] != 0;
    }
    if (direct) {
        // A stream without a complete parallel block index takes the same
        // GPU decoder in input order. Slice long streams for WDDM.
        for (U round = 0; ; ++round) {
            check(round < 32768, "GPU PNG direct inflate exceeded the stream limit");
            ctx.run("mica_png_inflate", b.count, 32, input, b.jobs, out, tokens, b.index, b.status, b.count);
            ctx.download(b.report.data(), b.status, sizeof(Status) * b.count);
            ++rounds;
            // The existing restart record gives the true bit position,
            // relative to BFINAL. No extra device synchronization here.
            if (progress) for (size_t i=0;i<b.count;++i) {
                const auto& st=b.report[i];
                if (st.code==pending)
                    progress(i,st.bits,Wide(b.work[i].bytes-6)*8);
            }
            if (std::none_of(b.report.begin(), b.report.end(),
                             [](auto& st) { return st.code == pending; })) break;
        }
    }
    const auto* flag=std::getenv("MICA_PNG_STATS");
    if (flag && flag[0]=='1' && !flag[1])
        std::fprintf(stderr,"MICA_PNG_STATS images=%u idat=%u raw=%u candidates=%u accepted=%u direct=%u "
                     "rounds=%u page_requests=%u page_capacity=%u scan_us=%lld validate_us=%lld chain_us=%lld resolve_us=%lld direct_us=%lld\n",
                     b.count,b.total,b.raw,counts[0],counts[1],direct?1u:0u,rounds,counts[2],maxPages,scan,validate,chain,
                     resolve,direct?since():0LL);
}

struct Predictor {
    static constexpr U stripe = 32768;
    Device decisions, models, stats, offsets, slices, prior, tails, ranks, prefix, portions;
    Device window = 0, resolved = 0;
    U step = 0;
    size_t plan(const Layout& b, bool decode) {
        Pool p;
        const U span = step ? step + stripe + 258 : b.raw;
        auto tailSize = 2ull * 8192 * ((step ? 1 : b.count) + (span >> 15) + 1);
        if (step) {
            window = p.add(sizeof(Job));
            resolved = p.add(4ull * b.raw);
        }
        decisions = p.add(4ull * span);
        models = p.add(16ull * b.count);
        stats = p.add(16ull * b.count);
        slices = p.add(16ull * b.count);
        offsets = p.add(4ull * b.blocks);
        prior = p.add(2ull * span);
        tails = p.add(tailSize);
        ranks = p.add(2ull * span);
        prefix = p.add(tailSize);
        // The dictionary is dead after matching. The encoder uses it for
        // block summaries. A full-size decoder uses it for 4-byte edits.
        portions = prior;
        if (!decode) p.bytes = std::max(p.bytes, size_t(portions + 8ull * 16 * b.blocks));
        return p.bytes;
    }
    Predictor(Layout& b, Buffer& scratch, size_t& available, size_t budget = SIZE_MAX) {
        size_t bytes = plan(b, budget != SIZE_MAX);
        if (bytes > budget) {
            for (step = 16u << 20; ; step >>= 1) {
                bytes = plan(b, true);
                if (bytes <= budget || step == stripe) break;
            }
        }
        auto base = scratch.reserve(bytes);
        available = std::max(available, bytes);
        if (step) {
            window += base;
            resolved += base;
        }
        decisions += base;
        models += base;
        stats += base;
        offsets += base;
        slices += base;
        prior += base;
        tails += base;
        ranks += base;
        prefix += base;
        portions += base;
    }
    void run(Context& ctx, Layout& b, Device raw, Device truth = 0) const {
        auto predict = [&](U count, Device jobs, Device data, Device model, U bytes) {
            const auto [stripes, positions] = Context::predictionGrid(count, bytes);
            ctx.run("mica_png_links", stripes, Context::historyThreads, data, jobs, model, prior, tails, ranks, prefix, count);
#ifdef MICA_METAL
            ctx.run("mica_png_distances", positions, 128, data, jobs, model, prior, tails, count);
#endif
            ctx.run("mica_png_predict", positions, 128, data, jobs, model,
                    prior, tails, ranks, prefix, decisions, truth, count);
        };
        if (!step) return predict(b.count, b.jobs, raw, models, b.raw);
        // A complete preceding stripe preserves the history and its ranks.
        // The next lazy match may start one byte later and span 258 bytes.
        for (U i = 0; i < b.count; ++i) {
            auto j = b.work[i];
            auto model = models + 16ull * i;
            for (U start = 0; start < j.size; start += step) {
                U n = std::min(step, j.size - start);
                U left = start ? start - stripe : 0;
                U end = std::min(j.size, start + n + 258);
                Job part{0, 0, 0, end - left, 0, 0};
                ctx.upload(window, &part, sizeof(part));
                predict(1, window, raw + j.output + left, model, part.size);
                ctx.run("mica_png_resolve_tokens", std::min(4096u, (n + 255) / 256), 256,
                        decisions, model, start - left, n, part.size, resolved + 4ull * (j.output + start));
            }
        }
    }
};
}

void Codec::release() {
    prepared = 0;
    std::vector<Image>().swap(preparedJobs);
    descriptors.reset();
    canvas.reset();
    recipe.reset();
    stream.reset();
    scanlines.reset();
    decisions.reset();
    scratch.reset();
    scratchBytes = 0;
}
std::vector<Slice> Codec::decodePixels(Device input, U total, const std::vector<Image>& jobs) {
    return process(input, total, jobs, false);
}
std::vector<Slice> Codec::encode(Device input, U total, const std::vector<Image>& jobs) {
    prepare(input, total, jobs);
    return finish(input, total, jobs, std::vector<U>(jobs.size(), 1));
}
std::vector<Slice> Codec::prepare(Device input, U total, const std::vector<Image>& jobs,
                                  const InflateProgress& progress) {
    return process(input, total, jobs, true,progress);
}
std::vector<Slice> Codec::process(Device input, U total, const std::vector<Image>& jobs, bool replay,
                                  const InflateProgress& progress) {
    prepared = 0;
    check(input != 0, "Missing GPU PNG input");
    Layout b(ctx, descriptors, jobs, total, replay ? Layout::capture : Layout::pixelsOnly);
    auto filtered = scanlines.reserve(b.raw);
    auto image = canvas.reserve(b.pixels);
    Device tokens = replay ? decisions.reserve(4ull * b.raw) : 0;
    if (replay) ctx.fill(tokens, 255, 4ull * b.raw);
    inflate(ctx, b, scratch, scratchBytes, input, filtered, tokens,progress);
    ctx.run("mica_png_unfilter", b.count * 4, 128, filtered, b.formats, image, b.filters, b.status, b.count);
    if (replay) {
        preparedJobs = jobs;
        preparedBytes = total;
        prepared = input;
    }
    ctx.download(b.report.data(), b.status, sizeof(Status) * b.count);
    for (U i = 0; i < b.count; ++i) b.slices[i].status = b.report[i].code;
    return b.slices;
}
std::vector<Slice> Codec::finish(Device input, U total, const std::vector<Image>& jobs,
                                 const std::vector<U>& keep) {
    static_assert(sizeof(Image) == 20 && sizeof(Slice) == 16);
    check(prepared && input == prepared && total == preparedBytes && keep.size() == jobs.size() &&
          jobs.size() == preparedJobs.size() &&
          !std::memcmp(jobs.data(), preparedJobs.data(), sizeof(Image) * jobs.size()),
          "GPU PNG finish requires the original prepared batch");
    prepared = 0;
    Layout b(ctx, descriptors, jobs, total, Layout::reuse);
    Device filtered = scanlines.data(), tokens = decisions.data();
    {
        Predictor m(b, scratch, scratchBytes);
        ctx.upload(m.slices, keep.data(), 4ull * b.count);
        ctx.run("mica_png_select", (b.count + 255) / 256, 256, m.slices, b.status, b.count);
        ctx.zero(m.stats, 16ull * b.count);
        ctx.run("mica_png_profile", b.count * 128, 128, b.jobs, tokens, b.status, m.stats, b.count);
#ifdef MICA_METAL
        // Selection words remain in m.slices until mica_png_layout below.
        ctx.run("mica_png_model", (b.count + 255) / 256, 256, input, b.jobs, m.stats, m.models, b.count, m.slices);
#else
        ctx.run("mica_png_model", (b.count + 255) / 256, 256, input, b.jobs, m.stats, m.models, b.count);
#endif
        m.run(ctx, b, filtered, tokens);
        ctx.run("mica_png_cost", b.count * 128, 256, input, b.jobs, filtered, tokens,
                m.decisions, b.index, b.status, m.models, m.offsets, m.portions, b.count);
        ctx.run("mica_png_layout", (b.count + 127) / 128, 128, b.jobs, b.formats,
                b.status, m.offsets, m.slices, b.count);
        ctx.run("mica_png_offsets", 1, 32, m.slices, b.counters, b.count);
        U bytes = 0;
        ctx.download(&bytes, b.counters, 4);
        auto dest = recipe.reserve(bytes);
        ctx.run("mica_png_header", b.count, 256, input, b.jobs, b.formats, b.filters, b.status,
                m.models, m.slices, dest, b.count);
        ctx.run("mica_png_record", b.count * 128, 256, input, b.jobs, b.formats, filtered,
                tokens, m.decisions, b.index, b.status, m.models, m.offsets, m.portions, m.slices, dest, b.count);
        ctx.download(b.slices.data(), m.slices, 16ull * b.count);
        return b.slices;
    }
}

std::vector<U> Codec::decode(Device pixels, U pixelBytes, Device recipes, U recipeBytes,
                             const std::vector<Image>& jobs, const std::vector<Slice>& slices) {
    prepared = 0;
    check(pixels && recipes && slices.size() == jobs.size() && recipeBytes <= maxInput,
          "Invalid GPU PNG reconstruction inputs");
    decisions.reset(); // an earlier encode's truth table is no longer needed
    Layout b(ctx, descriptors, jobs, maxInput);
    std::vector<std::pair<U, U>> pixelRanges, recipeRanges;
    for (U i = 0; i < b.count; ++i) {
        const Slice& s = slices[i];
        const U n = b.work[i].size - jobs[i].height;
        check(!s.status && s.recipeOffset <= recipeBytes && s.recipeBytes <= recipeBytes - s.recipeOffset &&
              s.pixelOffset <= pixelBytes && n <= pixelBytes - s.pixelOffset,
              "Invalid GPU PNG reconstruction slice");
        b.planes[i].pixels = s.pixelOffset;
        pixelRanges.emplace_back(s.pixelOffset, s.pixelOffset + n);
        recipeRanges.emplace_back(s.recipeOffset, s.recipeOffset + s.recipeBytes);
    }
    disjoint(pixelRanges);
    disjoint(recipeRanges);
    ctx.upload(b.formats, b.planes.data(), sizeof(Plane) * b.count);
    auto filtered = scanlines.reserve(b.raw);
    auto restored = stream.reserve(size_t(b.total) + 4);
    ctx.zero(restored, size_t(b.total) + 4);
    Predictor m(b, scratch, scratchBytes, ctx.limit - ctx.allocated + scratchBytes);
    ctx.upload(m.slices, slices.data(), 16ull * b.count);
    ctx.run("mica_png_open", b.count, 128, recipes, m.slices, b.jobs, b.formats,
            m.models, b.index, m.offsets, b.filters, restored, b.status, b.count);
    ctx.run("mica_png_filter", b.count * 128, 256, pixels, b.formats, b.filters, filtered, b.status, b.count);
    m.run(ctx, b, filtered);
    Device predicted = m.step ? 0 : m.decisions;
    Device overrides = m.step ? m.resolved : m.prior;
    if (!m.step) ctx.fill(overrides, 255, 4ull * b.raw);
    ctx.run("mica_png_replay", b.count * 128, 32, recipes, m.slices, b.jobs, m.models, b.index,
            m.offsets, filtered, predicted, overrides, restored, b.status, b.count);
    ctx.run("mica_png_sums", b.count * 64, 256, b.jobs, filtered, restored, b.status,
            U(0), b.sums, b.count);
    ctx.run("mica_png_verify", (b.count + 255) / 256, 256, recipes, m.slices, b.jobs,
            b.sums, b.status, b.count);
    ctx.download(b.report.data(), b.status, sizeof(Status) * b.count);
    std::vector<U> result;
    result.reserve(b.count);
    for (auto& st : b.report) result.push_back(st.code);
    return result;
}
}
#endif
