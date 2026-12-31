#include "gsc1.hpp"
#include "../../../common/image_limits.hpp"

namespace mica::cuda {
namespace {
constexpr U page = gsc_layout::chunkBytes;
constexpr U pitch = page + 4;
constexpr U contexts = gsc_layout::models, tokens = gsc_layout::alphabet;
constexpr U modelSize = contexts * tokens * sizeof(uint16_t);
constexpr U coefficientSize = gsc_layout::coefficientBytes;
constexpr U predWidth(U mode) { return mode == Frame::predictive ? gsc_layout::medWidth : gsc_layout::fitWidth; }
constexpr U predPitch(U mode) { return predWidth(mode) * gsc_layout::rows * 4 + 4; }
constexpr U maxBytes = 64u << 20;
constexpr U maxFrame = 512u << 20;
constexpr U groups(U n, U width = page) { return n / width + (n % width != 0); }
U tiles(U w, U h) { return groups(w, 64) * groups(h, 64); }
U regions(U w, U h, U mode) {
    return groups(w, predWidth(mode)) * groups(h, gsc_layout::rows);
}
U palGrid(U count) { return std::min(groups(count, 256), 256u); }
void validateImage(U w, U h, U c, U stride, size_t source) {
    check((c == 3 || c == 4) && shlimit::dimensions(w, h) &&
          stride >= w * c && stride <= w * c + 3, "Invalid GSC1 raster");
    check(shlimit::fits(w, h, source), "GSC1 image exceeds the host memory budget");
}
}

U Frame::bits() const {
    const U colors = aux / 4;
    return colors == 1 ? 0 : colors <= 2 ? 1 : colors <= 4 ? 2 : colors <= 16 ? 4 : 8;
}

U Frame::symbols() const {
    if (mode == indexed) return width * height;
    return mode == palette ? U((Wide(width) * height * bits() + 7) / 8) : size;
}

Frame Frame::read(const Byte* data, size_t length) {
    check(data && length >= sizeof(Frame) + 8 && length <= maxFrame, "Invalid GSC1 length");
    Frame f;
    std::memcpy(&f, data, sizeof(f));
    check(f.magic == signature && f.mode <= regression, "Unknown GSC1 version or mode");
    if (f.mode == bytes) {
        check(!(f.width | f.height | f.stride | f.channels | f.aux) && f.size <= maxBytes,
              "Invalid GSC1 byte block");
    } else {
        validateImage(f.width, f.height, f.channels, f.stride, length);
        check(Wide(f.stride) * f.height == f.size, "Inconsistent GSC1 dimensions");
        if (f.mode == palette)
            check(f.aux >= 4 && f.aux <= 1024 && !(f.aux % 4) &&
                  f.stride == f.width * f.channels, "Invalid GSC1 palette");
        else if (f.mode == predictive || f.mode == regression) {
            const U fixed = f.mode == regression ? coefficientSize : 0;
            check(f.aux >= fixed + contexts && f.aux <= fixed + modelSize && !(f.aux % 4) &&
                  f.stride == f.width * f.channels, "Invalid GSC1 predictor");
        } else if (f.mode == indexed)
            check(f.aux >= 16 && f.aux <= 2048 && !(f.aux % 8) &&
                  f.stride == f.width * f.channels, "Invalid GSC1 indexed image");
        else check(!f.aux, "Unexpected GSC1 model");
    }
    const U symbols = f.symbols();
    U expected = f.mode >= predictive ? regions(f.width, f.height, f.mode) : groups(symbols);
    check(f.blocks == expected && f.payload <= symbols + f.blocks &&
          f.payload >= 2 * f.blocks && f.body() + f.payload + 4 == length,
          "Invalid GSC1 payload size");
    check(data[f.offset()] == 0 && data[f.offset() + 1] == 0 &&
          data[f.offset() + 2] == 0 && data[f.offset() + 3] == 0,
          "Invalid first GSC1 offset");
    return f;
}

Codec::Codec() {
    cuda.open();
    cuda.run("gsc_crc_table", 4, 256, crcTable.reserve(32 * 1024 * sizeof(U)));
    status.reserve(8);
}

void Codec::releaseScratch() noexcept {
    for (auto* buffer : {&sums, &raw, &transformed, &slots, &sizes, &packet,
                         &palette, &indices, &model, &lookup, &features, &stats})
        buffer->reset();
}

void Codec::crc(Device src, U n, Device length, Device dest, Device error) {
    auto count = groups(n);
    sums.reserve(4 * count);
    cuda.run("gsc_crc", count, 256, src, n, length, crcTable.data(), sums.data());
    cuda.run("gsc_crc_finish", 1, 256, n, length, crcTable.data(), sums.data(), dest, error);
}

void HostBuffer::reset() noexcept {
    if (pinned) ctx.api.hostFree(pinned);
    pinned = nullptr;
    reserved = 0;
}

View HostBuffer::read(Device src, size_t n, Device flag, U* result) {
    if (!n) {
        if (flag) ctx.download(result,flag,sizeof(U));
        return {nullptr,0};
    }
    // Bound locked memory even for very large valid inputs. In low-memory
    // conditions ordinary host RAM still supports the same GPU data path.
    constexpr size_t limit = 128u << 20;
    if (n > reserved && n <= limit) {
        reset();
        size_t next = 64u << 10;
        while (next < n) next *= 2;
        void* p = nullptr;
        int rc = ctx.api.hostAlloc(&p, next + sizeof(U));
        if (rc && rc != 2) ctx.call(rc, "page-locked host allocation");
        if (!rc) {
            pinned = static_cast<Byte*>(p);
            reserved = next;
        }
    }
    if (n <= reserved) {
        if (!pageable.empty()) Bytes().swap(pageable);
        // Enqueue the status copy on the same stream as the synchronous
        // data copy. Expose the view only after both are complete.
        if (flag) ctx.call(ctx.api.downloadAsync(pinned+reserved,flag,sizeof(U),nullptr),
                           "readback status");
        ctx.download(pinned,src,n);
        if (flag) std::memcpy(result,pinned+reserved,sizeof(U));
        return {pinned,n};
    }
    reset();
    pageable.resize(n);
    if (flag) ctx.download(result,flag,sizeof(U));
    ctx.download(pageable.data(),src,n);
    return {pageable.data(),n};
}

View Codec::encodeImage(const Byte* data, U w, U h, U c, U stride, Preset preset) {
    if (!stride) stride = w * c;
    validateImage(w, h, c, stride, 0);
    U n = stride * h;
    check(data != nullptr, "Missing GSC1 raster");
    cuda.upload(raw.reserve(n), data, n);
    return encode(n, w, h, c, stride, preset);
}

Bytes Codec::encodeBytes(const Byte* data, size_t n) {
    check(n <= maxBytes && (data || !n), "GSC1 expects a byte batch up to 64 MiB");
    cuda.upload(raw.reserve(n), data, n);
    return encode(U(n), 0, 0, 0, 0).copy();
}

Bytes Codec::encodeRaster(Device input, U w, U h, U c) {
    check(input && c>=1 && c<=4 && shlimit::dimensions(w,h), "Invalid CUDA archive raster");
    U n=w*h*c;
    if (c>=3) validateImage(w,h,c,w*c,0);
    else check(n<=maxBytes, "Packed PNG exceeds byte frame limit");
    cuda.copy(raw.reserve(n),input,n);
    return (c>=3 ? encode(n,w,h,c,w*c,Preset::fast,true) : encode(n,0,0,0,0)).copy();
}

void Codec::decodeRaster(const Byte* stream, size_t length, Device dest, U w, U h, U c) {
    check(dest && c>=1 && c<=4 && shlimit::dimensions(w,h), "Invalid archive raster dimensions");
    auto f=Frame::read(stream,length);
    check(f.size==w*h*c && (c>=3 ? f.width==w && f.height==h && f.channels==c && f.stride==w*c
                                : f.mode==Frame::bytes), "GSC1 archive raster mismatch");
    cuda.copy(dest,restore(f,stream,length),f.size);
}

void Codec::fit(Device src, U w, U h, U c, Device coeff, Device records, Device hist) {
    // Sample only the current image. Bound the gather and the normal
    // equations independently of the maximum image dimensions.
    const U pixels = w * h;
    const U step = std::max(17u, groups(pixels, 32768) | 1u);
    const U count = groups(pixels, step);
    constexpr U sets = gsc_layout::channels * gsc_layout::groups;
    constexpr U terms = gsc_layout::taps * (gsc_layout::taps + 3) / 2;
    constexpr U matrixBytes = sets * terms * 8;
    auto sums = stats.reserve(matrixBytes + 4 * sets + 4 * 1024);
    auto counters = sums + matrixBytes;
    auto jobs = counters + 4 * sets;
    auto samples = features.reserve(std::max<size_t>(16ull * pixels, (32 * 3 + sets * 4) * count));
    auto ranks = samples + 32 * 3 * count;
    cuda.zero(counters, 4 * sets);
    cuda.run("gsc_samples", 3 * groups(count, 128), 128, src, w, h, c, step, count, samples, ranks, counters);
    cuda.run("gsc_sample_jobs", 1, 128, counters, jobs);
    for (U round = 0; round < 2; ++round) {
        cuda.zero(sums, matrixBytes);
        cuda.run("gsc_accumulate", sets + groups(3 * count, 128), 128, samples, ranks, counters, jobs,
                 count, round, coeff, sums);
        cuda.run("gsc_solve", sets, 32, sums, coeff);
    }
    cuda.run("gsc_fit_residuals", groups(pixels, 256), 256, src, w, h, c, samples, coeff);
    cuda.run("gsc_fit_histogram", groups(pixels, 256), 256, predWidth(Frame::regression), w, h, c, samples, records, hist);
}

View Codec::encode(U n, U w, U h, U c, U stride, Preset preset, bool archive) {
    U aux = 0, mode = Frame::bytes, symbols = n;
    auto src = raw.data();
    if (w && stride == w * c) {
        U info[4]{};
        const U pixels = w * h;
        auto work = palette.reserve(8192);
        cuda.zero(work, 8192);
        cuda.run("pal_find", palGrid(pixels), 256, src, pixels, c, work);
        cuda.run("pal_finish", 1, 256, work, pixels);
        cuda.download(info, work, sizeof(info));
        if (!info[1] && info[0] && info[0] <= 256 && 4 * info[0] + info[3] < n) {
            mode = Frame::palette;
            aux = info[0] * 4;
            symbols = info[3];
            if (symbols) {
                auto index = indices.reserve(pixels);
                cuda.run("pal_map", palGrid(pixels), 256, src, pixels, c, work, index);
                src = index;
                if (pixels > 1024 && info[0] > 1) {
                    mode = Frame::indexed;
                    aux *= 2;
                    symbols = pixels;
                } else if (info[2] != 8) {
                    src = transformed.reserve(symbols);
                    cuda.run("pal_pack", palGrid(pixels), 256, index, pixels, info[2], src);
                }
            }
        }
    }
    if (w && mode == Frame::bytes && stride == w * c && n >= 2 * modelSize &&
        Wide(regions(w, h, Frame::predictive)) * predPitch(Frame::predictive) <= cuda.limit / 3) {
        // On larger rasters the fitted model pays for its setup even in
        // the fast preset. Archive batches use the compact work area.
        const U threshold = preset == Preset::normal ? 16384u : (1u << 20);
        bool train = !archive && w >= 32 && h >= 16 && w * h >= threshold &&
                     Wide(w) * h * 40 <= cuda.limit &&
                     Wide(regions(w,h,Frame::regression))*predPitch(Frame::regression) <= cuda.limit/3;
        mode = train ? Frame::regression : Frame::predictive;
        aux = modelSize + (train ? coefficientSize : 0);
    } else if (w && mode == Frame::bytes) {
        mode = Frame::tiled;
        src = transformed.reserve(n);
        cuda.run("img_forward", tiles(w, h), 256, raw.data(), src, w, h, stride, c);
    }

    const U blocks = mode >= Frame::predictive ? regions(w, h, mode) : groups(symbols);
    const U header = sizeof(Frame) + aux;
    const U body = header + 4 * (blocks + 1);
    const U cap = body + symbols + blocks + 4;
    auto out = packet.reserve(cap);
    bool predictive = mode == Frame::predictive || mode == Frame::regression;
    auto store = slots.reserve(size_t(blocks) * (predictive ? predPitch(mode) : pitch));
    auto lens = sizes.reserve(size_t(blocks) * 4);
    if (predictive) {
        auto records = transformed.reserve(8ull * w * h);
        auto hist = model.reserve(4 * modelSize);
        cuda.zero(hist, 2 * modelSize);
        Device table = out + sizeof(Frame);
        if (mode == Frame::regression) {
            fit(src, w, h, c, table, records, hist);
            table += coefficientSize;
        } else if (Wide(w)*h*40 <= cuda.limit && !archive) {
            // The raster is already available at encode time. No pixel
            // has to wait for the previous diagonal to compute its error.
            auto tmp = features.reserve(16ull*w*h);
            cuda.run("gsc_med_residuals", groups(w*h,256), 256, src, w, h, c, tmp);
            cuda.run("gsc_fit_histogram", groups(w*h,256), 256, predWidth(mode), w, h, c, tmp, records, hist);
        } else cuda.run("gsc_analyze", blocks, 32, src, w, h, c, records, hist);
        cuda.run("gsc_model", contexts, 32, hist, table);
        cuda.run("gsc_model_pack", 1, 256, table, contexts, table, status.data() + 4);
        cuda.run("gsc_pred_encode", blocks, 32, src, w, h, c, records, hist, store, lens, predWidth(mode));
    } else if (mode == Frame::indexed) {
        auto work = model.reserve(17408);
        cuda.zero(work, 17408);
        cuda.run("pal_ans_hist", palGrid(symbols), 256, src, w, h, aux / 8, work);
        cuda.run("pal_ans_build", 8, 256, work, aux / 8);
        cuda.run("pal_ans_encode", blocks, 256, src, w, h, aux / 8, work, store, lens);
        cuda.copy(out + sizeof(Frame), palette.data() + 16, aux / 2);
        cuda.copy(out + sizeof(Frame) + aux / 2, work, aux / 2);
    } else {
        if (aux) cuda.copy(out + sizeof(Frame), palette.data() + 16, aux);
        cuda.run("gsc_encode", blocks, 128, src, symbols, store, lens);
        if (mode == Frame::bytes) cuda.run("gsc_lz_encode", blocks, 128, src, symbols, store, lens);
    }
    cuda.run("gsc_scan", 1, 256, out, lens, blocks, n, mode, w, h, stride, c, aux, status.data());
    if (predictive)
        cuda.run("gsc_pred_compact", blocks, 256, store, out);
    else cuda.run("gsc_compact", blocks, 256, store, pitch, out + header, out + body);
    crc(raw.data(), n, 0, out + offsetof(Frame, checksum));
    crc(out, cap - 4, status.data(), out);
    U total = 0;
    // A bounded extra copy for small images saves one driver round trip.
    const bool single = cap <= (384u << 10);
    View result{};
    if (single) result = encodedHost.read(out,cap,status.data(),&total);
    else cuda.download(&total, status.data(), sizeof(total));
    check(total >= body - aux + 4 && total <= cap && total <= maxFrame, "GSC1 encoded frame too large");
    if (single) return {result.data,total};
    return encodedHost.read(out,total);
}

Device Codec::restore(const Frame& f, const Byte* data, size_t length, View* result) {
    auto in = packet.reserve(length);
    if (encodedHost.owns(data,length))
        cuda.call(cuda.api.uploadAsync(in,data,length,nullptr),"upload pinned packet");
    else cuda.upload(in, data, length);
    const auto error = status.data();
    cuda.zero(error, 4);
    crc(in, U(length - 4), 0, in + length - 4, error);
    const auto dst = raw.reserve(f.size);
    const U n = f.symbols();
    bool predictive = f.mode == Frame::predictive || f.mode == Frame::regression;
    auto symbols = f.mode && !predictive ? transformed.reserve(n) : dst;
    if (predictive) {
        auto lut = lookup.reserve(contexts * (tokens / 2) * sizeof(U));
        auto table = model.reserve(modelSize);
        const U fixed = f.mode == Frame::regression ? coefficientSize : 0;
        cuda.run("gsc_model_unpack", 1, 256, in + sizeof(Frame) + fixed, f.aux - fixed, contexts, table, error);
        cuda.run("gsc_lookup", contexts, 32, table, lut, error);
        if (fixed)
            cuda.run("gsc_fit_decode", f.blocks, 32, in + f.body(), f.payload, in + f.offset(),
                     f.width, f.height, f.channels, lut, dst, error, in + sizeof(Frame));
        else
            cuda.run("gsc_pred_decode", f.blocks, 32, in + f.body(), f.payload, in + f.offset(),
                     f.width, f.height, f.channels, lut, dst, error);
    } else if (f.mode == Frame::indexed) {
        auto lut = lookup.reserve(40960);
        cuda.run("pal_ans_prepare", 8, 256, in + sizeof(Frame) + f.aux / 2, f.aux / 8, lut, error);
        cuda.run("pal_ans_decode", f.blocks, 256, in + f.body(), f.payload, in + f.offset(),
                 f.width, f.height, f.aux / 8, lut, symbols, error);
        cuda.run("pal_expand", palGrid(n), 256, symbols, n, f.channels, in + sizeof(Frame),
                 f.aux / 8, dst, error);
    } else cuda.run("gsc_decode", f.blocks, 128, in + f.body(), f.payload, in + f.offset(), n, symbols, error);
    if (f.mode == Frame::palette)
        cuda.run("pal_restore", palGrid(f.width * f.height), 256, symbols, n,
                 f.width * f.height, f.channels, in + sizeof(Frame), f.aux / 4, f.bits(), dst, error);
    else if (f.mode == Frame::tiled)
        cuda.run("img_inverse", tiles(f.width, f.height), 256, symbols, dst,
                 f.width, f.height, f.stride, f.channels);
    crc(dst, f.size, 0, in + offsetof(Frame, checksum), error);
    U code = 0;
    if (result) *result = decodedHost.read(dst,f.size,error,&code);
    else cuda.download(&code, error, 4);
    check(!code, "GSC1 invalid stream or checksum mismatch");
    return dst;
}

Bytes Codec::decode(const Byte* data, size_t length) {
    return decodeImage(data,length).copy();
}

View Codec::decodeImage(const Byte* data, size_t length) {
    auto f = Frame::read(data, length);
    View result{};
    restore(f,data,length,&result);
    return result;
}

void Codec::verify(const Byte* data, size_t length) {
    restore(Frame::read(data, length), data, length);
}
}
