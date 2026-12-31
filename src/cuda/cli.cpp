#include "cli.hpp"
#include "codec.hpp"
#include "../engine/common/file_io.hpp"
#ifdef MICA_ARCHIVE
#include "archive.hpp"
#endif
#include <fstream>
#include <iostream>

namespace mica::cuda {
namespace {
namespace fs = std::filesystem;

bool signature(const std::string& path, const char* magic) {
    std::ifstream input(shfile::inputPath(fs::u8path(path)), std::ios::binary);
    char tag[4];
    return input.read(tag, 4) && std::memcmp(tag, magic, 4) == 0;
}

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
    std::cout << "GSC1 · CUDA · " << f.width << " × " << f.height <<
        (f.channels == 4 ? " RGBA8" : " RGB8") << " · " << size << " B · 校验通过\n";
}
#endif
}

std::optional<int> route(const std::vector<std::string>& args) {
    if (args.size() < 2) return {};
    const auto& op = args[1];
    if (args.size() == 2 && op == "--cuda-devices") {
        Context ctx;
        std::cout << "CUDA driver " << ctx.version << '\n';
        for (auto& d : ctx.cards)
            std::cout << d.ordinal << "  " << d.name << "  sm_" << d.major << d.minor
                      << (d.supported() ? "" : " (unsupported)") << '\n';
        return 0;
    }
    if (args.size() == 2 && (op == "--help" || op == "-h")) {
        std::cout << "NVIDIA CUDA · 试验版 · 需计算能力 7.5+，MICA_CUDA_DEVICE 指定设备序号\n"
#ifdef MICA_ARCHIVE
                     "  shpack --cuda-devices\n"
                     "  shpack pack --cuda [--jobs N] [--progress] OUT.gsa PATH...\n"
                     "  shpack list|info|verify IN.gsa\n"
                     "  shpack unpack IN.gsa NEWDIR [条目]\n"
                     "  GSA1 按字节还原文件，仅 CUDA 版 CLI 支持。旧 SHPACK1 命令不变。\n\n";
#else
                     "  shc --cuda-devices\n"
                     "  shc pack gsc1 INPUT.png OUT.gsc\n"
                     "  shc info|verify IN.gsc\n"
                     "  shc unpack IN.gsc OUT.png\n"
                     "  GSC1 保留 PNG 像素，仅 CUDA 版 CLI 支持。保留原始文件请用 shpack pack --cuda。\n\n";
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
            if (flag == "--cuda") return archiveMain(args);
            if (flag == "--jobs" || flag == "--codec" || flag == "--budget") ++i;
        }
        if (op != "pack" && i < args.size() && signature(args[i], "GSA1")) return archiveMain(args);
    }
#else
    if (op == "pack" && args.size() >= 3 && args[2] == "gsc1") {
        check(args.size() == 5, "Usage: shc pack gsc1 INPUT.png OUTPUT.gsc");
        auto file = read(args[3]);
        Codec codec;
        auto stream = codec.encodePng(file);
        shfile::writeNew(fs::u8path(args[4]), stream);
        describe(Frame::read(stream.data(), stream.size()), stream.size());
        return 0;
    }
    const bool unpack = op == "unpack";
    if (unpack || op == "info" || op == "verify") {
        const size_t pos = args.size() > 2 && args[2] == "gsc1" ? 3 : 2;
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
