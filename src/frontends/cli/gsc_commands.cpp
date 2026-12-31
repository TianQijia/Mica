#include "gsc_commands.hpp"
#ifndef MICA_ARCHIVE
#include "gsc_batch.hpp"
#endif
#include "../../engine/gpu/common/formats/gsc1.hpp"
#include "../../engine/common/file_io.hpp"
#include <fstream>
#include <iostream>

namespace mica::gsc {
namespace {
namespace fs = std::filesystem;

bool signature(const std::string& path, const char* magic) {
    std::ifstream input(shfile::inputPath(fs::u8path(path)), std::ios::binary);
    char tag[4];
    return input.read(tag, 4) && std::memcmp(tag, magic, 4) == 0;
}

#ifdef MICA_CUDA
int selfTest() {
    // Exercise the loaded binary in memory, including alpha and PNG
    // readback. No files or external codecs are required.
    Codec codec;
    const auto& ctx = codec.context();
    const auto& card = ctx.cards.at(ctx.selected);
    std::cout << card.ordinal << "  " << card.name << "  sm_" << card.sm()
              << "  CUDA " << ctx.version / 1000 << '.' << (ctx.version % 1000) / 10 << "  "
              << (ctx.native ? "cubin sm_" : "PTX compute_") << (ctx.native ? ctx.native : ctx.ptx)
              << "\n显存 " << (ctx.totalBytes >> 20) << " MiB · 设备缓冲预算 " << (ctx.limit >> 20) << " MiB\n";
    constexpr U w=257, h=129;
    Bytes samples(w*h*4);
    for (U i=0;i<w*h;++i) {
        samples[i*4]=Byte(i);
        samples[i*4+1]=Byte(i/w);
        samples[i*4+2]=Byte((i%w)*7+i/w);
        samples[i*4+3]=Byte(i%19 ? 255 : 0);
    }
    auto bytes = codec.encodeBytes(samples.data(), samples.size());
    check(codec.decode(bytes.data(), bytes.size()) == samples, "CUDA byte round trip failed");
    auto image = codec.encodeImage(samples.data(), w, h, 4).copy();
    auto png = codec.decodePng(image);
    auto roundtrip = codec.encodePng(png);
    check(codec.decode(roundtrip.data(), roundtrip.size()) == samples, "CUDA PNG round trip failed");
    std::cout << "PASS · GSC1 / RGBA / PNG · 设备缓冲峰值 " << ctx.peak << " B\n";
    return 0;
}

#endif

#ifndef MICA_ARCHIVE
Bytes read(const std::string& path) {
    std::ifstream input(shfile::inputPath(fs::u8path(path)), std::ios::binary | std::ios::ate);
    auto n = input.tellg();
    check(n > 0 && n <= std::streamoff(512u << 20), "Cannot open GSC1 input or length exceeds 512 MiB");
    Bytes data(static_cast<size_t>(n));
    input.seekg(0);
    check(bool(input.read(reinterpret_cast<char*>(data.data()), data.size())) && input.peek() == EOF,
          "GSC1 input changed during reading");
    return data;
}

void describe(const Frame& f, size_t size) {
    std::cout << "GSC1 · " << backend << " · " << f.width << " × " << f.height <<
        (f.channels == 4 ? " RGBA8" : " RGB8") << " · " << size << " B · 校验通过\n";
}
// Stage the entire output tree on the destination volume. Neither a
// failed image nor a competing writer may publish a partial batch.
int batchMain(const std::string& input, const std::string& output, bool packing, bool fast) {
    const auto root = shfile::inputPath(fs::u8path(input));
    const auto items = batch::plan(root, packing, [](const fs::path& path) {
        (void)shfile::inputPath(path);
    });
    shfile::Stage stage(fs::u8path(output));
    Codec codec;
    batch::run(items, [](const batch::Item& item) {
        try {
            // The planner's lengths also bound prefetch memory. Fail if a
            // source changed before reading; read() checks the opened length.
            check(fs::file_size(shfile::inputPath(item.source)) == item.size,
                  "Batch source changed since enumeration");
            auto data = read(item.source.u8string());
            check(data.size() == item.size, "Batch source changed while reading");
            return data;
        } catch (const std::exception& e) {
            throw Error(item.source.u8string() + ": " + e.what());
        }
    }, [&](const batch::Item& item, Bytes& data) {
        auto convert = [&] {
            return packing ? codec.encodePng(data, fast ? Preset::fast : Preset::normal)
                           : codec.decodePng(data);
        };
        try {
            Bytes result;
            try { result = convert(); }
            catch (const BudgetError&) {
                // A previous larger image may have retained scratch. Retry
                // once with a clean work set; never hide real GPU errors.
#ifdef MICA_METAL
                codec.device().discard();
#endif
                codec.releaseScratch();
                result = convert();
            }
            const auto& ctx = codec.context();
            if (ctx.allocated > ctx.limit - ctx.limit / 4) codec.releaseScratch();
            return result;
        } catch (const std::exception& e) {
            throw Error(item.source.u8string() + ": " + e.what());
        }
    }, [&](const batch::Item& item, const Bytes& data) {
        const auto path = stage.dir / item.relative;
        fs::create_directories(path.parent_path());
        shfile::Output out(path, 0644);
        out.write(data);
        out.finish();
    });
    stage.commit(stage.dir);
    std::cout << "GSC1 · " << backend << " · " << items.size()
              << (packing ? " images packed" : " images unpacked") << '\n';
    return 0;
}
#endif
}

#ifdef MICA_METAL
std::optional<int> route(int argc, const char* const* argv) {
    try {
        return route({argv, argv + argc});
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
#endif

std::optional<int> route(const std::vector<std::string>& args) {
    if (args.size() < 2) return {};
    const auto& op = args[1];
#ifdef MICA_CUDA
    if (args.size() == 2 && op == "--cuda-check") return selfTest();
    if (args.size() == 2 && op == "--cuda-devices") {
        Context ctx;
        std::cout << "CUDA driver " << ctx.version << '\n';
        for (auto& d : ctx.cards) {
            std::cout << d.ordinal << "  " << d.name << "  sm_" << d.sm();
            if (!d.supported()) std::cout << " (unsupported)";
            else if (int target = d.binary()) std::cout << " (cubin sm_" << target << ')';
            else std::cout << " (PTX compute_75)";
            std::cout << '\n';
        }
        return 0;
    }
#endif
    if (args.size() == 2 && (op == "--help" || op == "-h")) {
#ifdef MICA_CUDA
        std::cout << "NVIDIA CUDA · 试验版 · 需计算能力 7.5+，MICA_CUDA_DEVICE 指定设备序号\n"
#ifdef MICA_ARCHIVE
                     "  shpack --cuda-devices | --cuda-check\n";
#else
                     "  shc --cuda-devices | --cuda-check\n";
#endif
#else
        std::cout << "Apple silicon · Metal · 试验版\n";
#endif
#ifdef MICA_ARCHIVE
        std::cout << "  shpack pack " << packFlag << " [--fast] [--jobs N] [--progress] OUT.gsa PATH...\n"
                     "  --fast 减少低收益图片试压，可能稍大，仍逐文件校验。\n"
                     "  shpack list|info|verify IN.gsa\n"
                     "  shpack unpack IN.gsa NEWDIR [条目]\n"
                     "  GSA1 按字节还原文件。旧 SHPACK1 命令不变。\n\n";
#else
        std::cout << "  shc pack gsc1 [--fast] INPUT.png OUT.gsc\n"
                     "  shc pack gsc1 [--fast] --batch INPUTDIR NEWDIR\n"
                     "  shc info|verify IN.gsc\n"
                     "  shc unpack IN.gsc OUT.png\n"
                     "  shc unpack --batch INPUTDIR NEWDIR\n"
                     "  GSC1 保留 PNG 像素，PNG 输入与输出各限 512 MiB。保留原始文件请用 shpack pack "
                  << packFlag << "。\n\n";
#endif
        return {};
    }
#ifdef MICA_ARCHIVE
    if (args.size() < 3) return {};
    if (op == "info" || op == "list") {
        if (signature(args.back(), "GSA1")) return archiveMain(args);
    } else if (op == "pack" || op == "unpack" || op == "verify") {
        size_t i = 2;
        while (i < args.size() && args[i].rfind("--", 0) == 0) {
            const auto& flag = args[i++];
            if (flag == "--") break;
            if (flag == packFlag) return archiveMain(args);
            if (flag == "--jobs" || flag == "--codec" || flag == "--budget") ++i;
        }
        if (op != "pack" && i < args.size() && signature(args[i], "GSA1")) return archiveMain(args);
    }
#else
    if (op == "pack" && args.size() >= 3 && args[2] == "gsc1") {
        size_t i = 3;
        bool fast = false, many = false;
        while (i < args.size() && args[i].rfind("--", 0) == 0) {
            const auto& flag = args[i++];
            if (flag == "--") break;
            if (flag == "--fast" && !fast) fast = true;
            else if (flag == "--batch" && !many) many = true;
            else throw Error("Unknown or repeated GSC1 option: " + flag);
        }
        check(args.size() == i + 2, "Usage: shc pack gsc1 [--fast] [--batch] INPUT OUTPUT");
        if (many) return batchMain(args[i], args[i+1], true, fast);
        auto file = read(args[i]);
        Codec codec;
        auto stream = codec.encodePng(file,fast ? Preset::fast : Preset::normal);
        shfile::writeNew(fs::u8path(args.back()), stream);
        describe(Frame::read(stream.data(), stream.size()), stream.size());
        return 0;
    }
    const bool unpack = op == "unpack";
    if (unpack) {
        const size_t i = args.size() > 2 && args[2] == "gsc1" ? 3 : 2;
        if (i < args.size() && args[i] == "--batch") {
            check(args.size() == i + 3, "Usage: shc unpack --batch INPUTDIR NEWDIR");
            return batchMain(args[i+1], args[i+2], false, false);
        }
    }
    if (unpack || op == "info" || op == "verify") {
        const size_t pos = args.size() == size_t(unpack ? 5 : 4) && args[2] == "gsc1" ? 3 : 2;
        if (args.size() != pos + (unpack ? 2 : 1)) return {};
        if (pos == 2 && !signature(args[2], "GSC1")) return {};
        auto stream = read(args[pos]);
        auto f = Frame::read(stream.data(), stream.size());
        check(f.mode != Frame::bytes, "Expected a GSC1 pixel stream");
        Codec codec;
        if (unpack) {
            auto image = codec.decodePng(stream);
            shfile::writeNew(fs::u8path(args[pos+1]), image);
        } else codec.verify(stream.data(), stream.size());
        describe(f, stream.size());
        return 0;
    }
#endif
    return {};
}
}
