#include "gsc1.hpp"
#include "viewer.hpp"
#include <thread>
#include "../../../common/image_limits.hpp"

#ifdef MICA_GSC_DEVICE
namespace mica::gsc {
using namespace wire;

DeviceCodec::DeviceCodec() {
    ctx.open();
    ctx.run("gsc_crc_table", 4, 256, crcTable.reserve(32 * 1024 * sizeof(U)));
#ifdef MICA_METAL
    // Allocation retries can discard a pending image. The persistent CRC
    // lookup must be initialized independently of the first such batch.
    ctx.synchronize();
#endif
    status.reserve(std::max(size_t(8), Context::rasterBatch * sizeof(U)));
}

void DeviceCodec::releaseScratch() noexcept {
    encodedHost.reset();
    decodedHost.reset();
    for (auto* buffer : {&sums, &raw, &transformed, &slots, &sizes, &packet,
                         &palette, &indices, &model, &lookup, &features, &stats})
        buffer->reset();
}

void DeviceCodec::crc(Device src, U n, Device length, Device dest, Device error) {
    auto count = groups(n);
    sums.reserve(4 * count);
    ctx.run("gsc_crc", count, 256, src, n, length, crcTable.data(), sums.data());
    ctx.run("gsc_crc_finish", 1, 256, n, length, crcTable.data(), sums.data(), dest, error);
}

View DeviceCodec::encodeImage(const Byte* data, U w, U h, U c, U stride, Preset preset) {
    if (!stride) stride = w * c;
    validateImage(w, h, c, stride, 0);
    U n = stride * h;
    check(data != nullptr, "Missing GSC1 raster");
    ctx.upload(raw.reserve(n), data, n);
    return encode(n, w, h, c, stride, preset);
}

Bytes DeviceCodec::encodeBytes(const Byte* data, size_t n) {
    check(n <= maxBytes && (data || !n), "GSC1 expects a byte batch up to 64 MiB");
    ctx.upload(raw.reserve(n), data, n);
    return encode(U(n), 0, 0, 0, 0).copy();
}

Bytes DeviceCodec::encodeRaster(Device input, U w, U h, U c, bool allowFit) {
    check(input && c >= 1 && c <= 4 && shlimit::dimensions(w, h), "Invalid GPU archive raster");
    const U n = w * h * c;
    if (c >= 3) validateImage(w, h, c, w*c, 0);
    else check(n <= maxBytes, "Packed PNG exceeds byte frame limit");
    // Archive canvases already live on the device. Both the coder and
    // the raw CRC read the exact slice, including any unaligned start.
    const auto preset = allowFit ? Preset::normal : Preset::fast;
    if (c < 3) return encode(n, 0, 0, 0, 0, Preset::fast, input).copy();
    return encode(n, w, h, c, w*c, preset, input).copy();
}

void DeviceCodec::decodeRasters(const std::vector<Raster>& rasters) {
    // Realign GPB1 packets before submission. Kernels run in order and
    // reuse scratch, but each frame retains its own destination and error
    // word so one readback can check the complete group.
    constexpr size_t batch = Context::rasterBatch;
    Frame frames[batch];
    size_t offsets[batch];
    U codes[batch];
    for (size_t begin = 0; begin < rasters.size(); begin += batch) {
        const size_t count = std::min(batch, rasters.size() - begin);
        size_t bytes = 0;
        for (size_t i = 0; i < count; ++i) {
            const auto& r = rasters[begin + i];
            const U w = r.width, h = r.height, c = r.channels;
            check(r.dest && c >= 1 && c <= 4 && shlimit::dimensions(w, h), "Invalid archive raster dimensions");
            const auto f = Frame::read(r.frame.data, r.frame.size);
            const bool shape = c < 3 ? f.mode == Frame::bytes :
                f.width == w && f.height == h && f.channels == c && f.stride == w*c;
            check(shape && f.size == w*h*c, "GSC1 archive raster mismatch");
            frames[i] = f;
            offsets[i] = bytes;
            bytes += (r.frame.size + 3) & ~size_t(3);
        }
        const Device input = packet.reserve(bytes);
        for (size_t i = 0; i < count; ++i) {
            const auto& view = rasters[begin + i].frame;
            ctx.upload(input + offsets[i], view.data, view.size);
        }
        const Device errors = status.data();
        ctx.zero(errors, count * sizeof(U));
        for (size_t i = 0; i < count; ++i) {
            const auto& r = rasters[begin + i];
            restoreFrame(frames[i], input + offsets[i], U(r.frame.size), r.dest, errors + i * sizeof(U));
        }
        ctx.download(codes, errors, count * sizeof(U));
        for (size_t i = 0; i < count; ++i) check(!codes[i], "GSC1 archive raster checksum mismatch");
    }
}

void DeviceCodec::fit(Device src, U w, U h, U c, Device coeff, Device records, Device hist) {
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
    ctx.zero(counters, 4 * sets);
    ctx.run("gsc_samples", 3 * groups(count, 128), 128, src, w, h, c, step, count, samples, ranks, counters);
    ctx.run("gsc_sample_jobs", 1, 128, counters, jobs);
    for (U round = 0; round < 2; ++round) {
        ctx.zero(sums, matrixBytes);
        ctx.run("gsc_accumulate", sets + groups(3 * count, 128), 128, samples, ranks, counters, jobs,
                 count, round, coeff, sums);
        ctx.run("gsc_solve", sets, 32, sums, coeff);
    }
    ctx.run("gsc_fit_residuals", groups(pixels, 256), 256, src, w, h, c, samples, coeff);
    ctx.run("gsc_fit_histogram", groups(pixels, 256), 256, predWidth(Frame::regression), w, h, c, samples, records, hist);
}

View DeviceCodec::encode(U n, U w, U h, U c, U stride, Preset preset, Device raster) {
    U aux = 0, mode = Frame::bytes, symbols = n;
    const bool archive = raster != 0;
    const Device input = archive ? raster : raw.data();
    auto src = input;
    const bool candidate = w && stride == w * c && n >= 2 * modelSize &&
        Wide(regions(w, h, Frame::predictive)) * predPitch(Frame::predictive) <= ctx.limit / 3;
#ifdef MICA_METAL
    // Above 1024 pixels every possible palette passes the size check.
    // Let Metal choose the path without a CPU readback if the working
    // set can accommodate both dispatch plans.
    const bool deferred = w && stride == w * c && w * h > 1024 &&
                          Wide(w) * h * 56 + (8u << 20) < ctx.limit - ctx.allocated &&
                          Wide(regions(w, h, Frame::indexed)) * pitch < ctx.limit / 4;
#else
    constexpr bool deferred = false;
#endif
    if (w && stride == w * c) {
        U info[4]{};
        const U pixels = w * h;
        auto work = palette.reserve(Context::paletteWorkspace);
        ctx.zero(work, 8192);
        ctx.run("pal_find", std::min(256u, groups(pixels, Context::paletteProbe)), 256, src, pixels, c, work);
        ctx.run("pal_finish", 1, 256, work, pixels);
        if (!deferred) ctx.download(info, work, sizeof(info));
        if (!info[1] && info[0] && info[0] <= 256 && 4 * info[0] + info[3] < n) {
            mode = Frame::palette;
            aux = info[0] * 4;
            symbols = info[3];
            if (symbols) {
                auto index = indices.reserve(pixels);
                ctx.run("pal_map", palGrid(pixels), 256, src, pixels, c, work, index);
                src = index;
                if (pixels > 1024 && info[0] > 1) {
                    mode = Frame::indexed;
                    aux *= 2;
                    symbols = pixels;
                } else if (info[2] != 8) {
                    src = transformed.reserve(symbols);
                    ctx.run("pal_pack", palGrid(pixels), 256, index, pixels, info[2], src);
                }
            }
        }
    }
    if (candidate && mode == Frame::bytes) {
        // On larger rasters the fitted model pays for its setup even in
        // the fast preset. Archive batches opt in for selected rasters.
        const U threshold = preset == Preset::normal ? 16384u : (1u << 20);
        const bool train = (!archive || preset == Preset::normal) && w >= 32 && h >= 16 &&
                           w * h >= threshold && Wide(w) * h * 40 <= ctx.limit &&
                           Wide(regions(w, h, Frame::regression)) * predPitch(Frame::regression) <= ctx.limit / 3;
        mode = train ? Frame::regression : Frame::predictive;
        aux = modelSize + (train ? coefficientSize : 0);
    } else if (w && mode == Frame::bytes) {
        mode = Frame::tiled;
        src = transformed.reserve(n);
    }

    const U blocks = mode >= Frame::predictive ? regions(w, h, mode) : groups(symbols);
    const U header = sizeof(Frame) + aux;
    const U body = header + 4 * (blocks + 1);
    const U indexedBlocks = deferred ? regions(w, h, Frame::indexed) : 0;
    // One buffer serves both possible outputs, including a narrow image
    // with more palette regions than uncompressed byte blocks.
    const U indexedCap = deferred ? U(sizeof(Frame)) + 2048 + 8 + 5 * indexedBlocks + w * h : 0;
    const U cap = std::max(body + symbols + blocks + 4, indexedCap);
    auto out = packet.reserve(cap);
    bool predictive = mode == Frame::predictive || mode == Frame::regression;
    const size_t slotCount = std::max(blocks, indexedBlocks);
    auto store = slots.reserve(slotCount * (predictive ? predPitch(mode) : pitch));
    auto lens = sizes.reserve(slotCount * 4);
    auto indexed = [&](Device index, U count, U colors) {
#ifdef MICA_METAL
        // The colour count is only known on the GPU on the indirect path.
        const auto colorCount = palette.data();
        constexpr U workspace = (256 + 8 * 256) * sizeof(U);
#else
        const auto colorCount = colors;
        constexpr U workspace = (256 + 2 * 8 * 256) * sizeof(U); // also reciprocal frequencies
#endif
        auto work = model.reserve(workspace);
        ctx.zero(work, workspace);
        ctx.run("pal_ans_hist", palGrid(w*h), 256, index, w, h, colorCount, work);
        ctx.run("pal_ans_build", 8, 256, work, colorCount);
        ctx.run("pal_ans_encode", count, 256, index, w, h, colorCount, work, store, lens);
#ifdef MICA_METAL
        if (!colors) {
            ctx.run("pal_aux", 1, 256, palette.data(), work, out + sizeof(Frame), status.data());
            return;
        }
#endif
        ctx.copy(out + sizeof(Frame), palette.data() + 16, colors * 4);
        ctx.copy(out + sizeof(Frame) + colors * 4, work, colors * 4);
    };
#ifdef MICA_METAL
    if (deferred) ctx.beginPaletteChoice(palette.data());
#endif
    if (predictive) {
        auto records = transformed.reserve(8ull * w * h);
        const U histogramBytes = 2 * modelSize * Context::histogramCopies;
        auto hist = model.reserve(std::max(4 * modelSize, histogramBytes));
        ctx.zero(hist, histogramBytes);
        Device table = out + sizeof(Frame);
        if (mode == Frame::regression) {
            fit(src, w, h, c, table, records, hist);
            table += coefficientSize;
        } else if (Wide(w)*h*40 <= ctx.limit && (!archive || deferred)) {
            // The raster is already available at encode time. No pixel
            // has to wait for the previous diagonal to compute its error.
            auto tmp = features.reserve(16ull*w*h);
            ctx.run("gsc_med_residuals", groups(w*h,256), 256, src, w, h, c, tmp);
            ctx.run("gsc_fit_histogram", groups(w*h,256), 256, predWidth(mode), w, h, c, tmp, records, hist);
        } else ctx.run("gsc_analyze", blocks, 32, src, w, h, c, records, hist);
        ctx.run("gsc_model", contexts, 32, hist, table);
        ctx.run("gsc_model_pack", 1, 256, table, contexts, table, status.data() + 4);
        ctx.run("gsc_pred_encode", blocks, 32, src, w, h, c, records, hist, store, lens, predWidth(mode));
    } else if (mode == Frame::indexed) {
        indexed(src, blocks, aux / 8);
    } else {
        if (mode == Frame::tiled)
            ctx.run("img_forward", tiles(w, h), 256, input, src, w, h, stride, c);
        if (aux) ctx.copy(out + sizeof(Frame), palette.data() + 16, aux);
        ctx.run("gsc_encode", blocks, 128, src, symbols, store, lens);
        if (mode == Frame::bytes) ctx.run("gsc_lz_encode", blocks, 128, src, symbols, store, lens);
    }
    ctx.run("gsc_scan", 1, 256, out, lens, blocks, n, mode, w, h, stride, c, aux, status.data());
    if (predictive)
        ctx.run("gsc_pred_compact", blocks, 256, store, out);
    else ctx.run("gsc_compact", blocks, 256, store, pitch, out + header, out + body);
#ifdef MICA_METAL
    if (deferred) {
        ctx.indexedPath();
        auto index = indices.reserve(w*h);
        ctx.run("pal_map", palGrid(w*h), 256, input, w*h, c, palette.data(), index);
        const U count = indexedBlocks;
        indexed(index, count, 0);
        ctx.run("gsc_scan", 1, 256, out, lens, count, n, U(Frame::indexed), w, h, stride, c, 0u, status.data());
        ctx.run("gsc_pred_compact", count, 256, store, out);
        ctx.endPaletteChoice();
    }
#endif
    crc(input, n, 0, out + offsetof(Frame, checksum));
    crc(out, cap - 4, status.data(), out);
    U total = 0;
    // A bounded extra copy on CUDA saves one round trip for small
    // images. Metal maps the completed allocation directly at either size.
    const bool single = cap <= (384u << 10);
    View result{};
    if (single) result = encodedHost.read(packet,cap,status.data(),&total);
    else ctx.download(&total, status.data(), sizeof(total));
    check(total >= (deferred ? 56 : body - aux + 4) && total <= cap && total <= maxFrame, "GSC1 encoded frame too large");
    if (single) return {result.data,total};
    return encodedHost.read(packet,total);
}

void DeviceCodec::restoreFrame(const Frame& f, Device in, U length, Device dst, Device error) {
    crc(in, length - 4, 0, in + length - 4, error);
    const U n = f.symbols();
    bool predictive = f.mode == Frame::predictive || f.mode == Frame::regression;
    auto symbols = f.mode && !predictive ? transformed.reserve(n) : dst;
    if (predictive) {
        constexpr U words = Context::lookupWords(1u << gsc_layout::precision, tokens);
        auto lut = lookup.reserve(contexts * words * sizeof(U));
        auto table = model.reserve(modelSize);
        const U fixed = f.mode == Frame::regression ? coefficientSize : 0;
        ctx.run("gsc_model_unpack", 1, 256, in + sizeof(Frame) + fixed, f.aux - fixed, contexts, table, error);
        ctx.run("gsc_lookup", contexts, 32, table, lut, error);
        if (fixed)
            ctx.run("gsc_fit_decode", f.blocks, 32, in + f.body(), f.payload, in + f.offset(),
                     f.width, f.height, f.channels, lut, dst, error, in + sizeof(Frame));
        else
            ctx.run("gsc_pred_decode", f.blocks, 32, in + f.body(), f.payload, in + f.offset(),
                     f.width, f.height, f.channels, lut, dst, error);
    } else if (f.mode == Frame::indexed) {
        auto lut = lookup.reserve(Context::paletteLookup);
        ctx.run("pal_ans_prepare", 8, 256, in + sizeof(Frame) + f.aux / 2, f.aux / 8, lut, error);
        ctx.run("pal_ans_decode", f.blocks, 256, in + f.body(), f.payload, in + f.offset(),
                 f.width, f.height, f.aux / 8, lut, symbols, error);
        ctx.run("pal_expand", palGrid(n), 256, symbols, n, f.channels, in + sizeof(Frame),
                 f.aux / 8, dst, error);
    } else ctx.run("gsc_decode", f.blocks, 128, in + f.body(), f.payload, in + f.offset(), n, symbols, error);
    if (f.mode == Frame::palette)
        ctx.run("pal_restore", palGrid(f.width * f.height), 256, symbols, n,
                 f.width * f.height, f.channels, in + sizeof(Frame), f.aux / 4, f.bits(), dst, error);
    else if (f.mode == Frame::tiled)
        ctx.run("img_inverse", tiles(f.width, f.height), 256, symbols, dst,
                 f.width, f.height, f.stride, f.channels);
    crc(dst, f.size, 0, in + offsetof(Frame, checksum), error);
}

Device DeviceCodec::restore(const Frame& f, const Byte* data, size_t length, View* result) {
    const auto in = encodedHost.upload(packet, data, length);
    const auto error = status.data();
    ctx.zero(error, 4);
    const auto dst = raw.reserve(f.size);
    restoreFrame(f, in, U(length), dst, error);
    U code = 0;
    if (result) *result = decodedHost.read(raw,f.size,error,&code);
    else ctx.download(&code, error, 4);
    check(!code, "GSC1 invalid stream or checksum mismatch");
    return dst;
}

Bytes DeviceCodec::decode(const Byte* data, size_t length) {
    return decodeImage(data,length).copy();
}

View DeviceCodec::decodeImage(const Byte* data, size_t length) {
    size_t rasterLength=0;
    auto f = Frame::readImageFile(data,length,&rasterLength);
    View result{};
    restore(f,data,rasterLength,&result);
    return result;
}

void DeviceCodec::verify(const Byte* data, size_t length) {
    size_t rasterLength=0;
    auto f=Frame::readImageFile(data,length,&rasterLength);
    restore(f,data,rasterLength);
}
}
#endif

namespace mica::gsc {
#ifdef MICA_METAL
std::string metalDeviceName();
#endif

Capability capability(Backend kind,[[maybe_unused]] bool checkSetup) {
    Capability result{kind,backendKey(kind),backendName(kind),false,false,"not compiled"};
#ifdef MICA_GSC_CPU
    if (kind==Backend::cpu) {
        result.compiled=result.available=true;
        result.reason.clear();
    }
#endif
#ifdef MICA_METAL
    if (kind==Backend::metal) {
        result.compiled=true;
        auto name=metalDeviceName();
        result.available=!name.empty();
        if (result.available) {
            result.name=std::move(name);
            result.reason.clear();
            if (checkSetup) try { Context probe; probe.open(); }
            catch (const BackendUnavailable& e) { result.available=false; result.reason=e.what(); }
        } else result.reason="no compatible Metal device";
    }
#endif
#ifdef MICA_CUDA
    if (kind==Backend::cuda) {
        result.compiled=true;
        result.reason="no compatible CUDA device or driver";
        try {
            Context inventory;
            const int index=inventory.findDevice();
            if (index>=0) {
                result.name=inventory.cards.at(size_t(index)).name;
                if (checkSetup) inventory.open();
                result.available=true;
                result.reason.clear();
            }
        } catch (const BackendUnavailable& e) {
            // Strict positive availability diagnosis. Invalid configuration
            // and internal errors must not become a silent CPU preference.
            result.available=false;
            result.reason=e.what();
        }
    }
#endif
    return result;
}

Backend resolveBackend(Backend request) {
    if (request==Backend::automatic) {
#ifdef MICA_METAL
        if (capability(Backend::metal).available) return Backend::metal;
#elif defined(MICA_CUDA)
        if (capability(Backend::cuda).available) return Backend::cuda;
#endif
#ifdef MICA_GSC_CPU
        return Backend::cpu;
#else
        throw Error("No compatible GSC1/GSA1 backend");
#endif
    }
    auto c=capability(request);
    if (!c.available) throw Error(std::string(c.key)+" backend unavailable: "+c.reason);
    return request;
}
Codec::Codec(Backend request,[[maybe_unused]] unsigned jobs):selected(resolveBackend(request)) {
#ifdef MICA_GSC_CPU
    auto openCpu=[&] {
        if (!jobs) jobs=std::clamp(std::thread::hardware_concurrency()/2,1u,8u);
        host=std::make_unique<cpu::Codec>(jobs);
    };
#endif
#if defined(MICA_GSC_CPU) && defined(MICA_GSC_DEVICE)
    selected=initializeBackend(request,selected,true,
        [&]{native=std::make_unique<DeviceCodec>();},openCpu);
#elif defined(MICA_GSC_CPU)
    openCpu();
#else
    native=std::make_unique<DeviceCodec>();
#endif
}
size_t Codec::limit() const {
#ifdef MICA_GSC_DEVICE
    if (native) return native->context().limit;
#endif
    return size_t(shlimit::budgetBytes());
}
size_t Codec::devicePeak() const {
#ifdef MICA_GSC_DEVICE
    if (native) return native->context().peak;
#endif
    return 0;
}
size_t Codec::deviceBytes() const {
#ifdef MICA_GSC_DEVICE
    if (native) return native->context().allocated;
#endif
    return 0;
}
DeviceUsage::~DeviceUsage() {
    const Codec* active=owner ? owner->get() : codec;
    if (output && active) {
        output->backend=active->backend();
        output->peakDeviceBytes=std::max(output->peakDeviceBytes,active->devicePeak());
        output->deviceBudget=active->onCpu()?0:active->limit();
    }
}
void Codec::releaseScratch() noexcept {
#ifdef MICA_METAL
    if (native) native->device().discard();
#endif
    visit([](auto& c){ c.releaseScratch(); });
}
Bytes Codec::encodePng(const Bytes& file,Preset preset) {
    return visit([&](auto& c){return c.encodePng(file,preset);});
}
Bytes Codec::decodePng(const Bytes& stream) {
    return visit([&](auto& c){return c.decodePng(stream);});
}
Bytes Codec::decodePng(const Bytes& stream,const ReadOptions& task) {
#ifdef MICA_GSC_DEVICE
    if (native) return native->decodePng(stream,task);
#endif
    return task.tracked(Backend::cpu,Phase::decoding,stream.size(),[&]{return decodePng(stream);});
}
View Codec::encodeImage(const Byte* pixels,U w,U h,U channels,U stride,Preset preset) {
    return visit([&](auto& c){return c.encodeImage(pixels,w,h,channels,stride,preset);});
}
View Codec::decodeImage(const Byte* data,size_t length) {
    return visit([&](auto& c){return c.decodeImage(data,length);});
}
Bytes Codec::encodeBytes(const Byte* data,size_t length) {
    return visit([&](auto& c){return c.encodeBytes(data,length);});
}
Bytes Codec::decode(const Byte* data,size_t length) { return decodeImage(data,length).copy(); }
void Codec::verify(const Byte* data,size_t length) {
#ifdef MICA_GSC_DEVICE
    if (native) return native->verify(data,length);
#endif
    (void)decodeImage(data,length);
}
} // namespace mica::gsc
