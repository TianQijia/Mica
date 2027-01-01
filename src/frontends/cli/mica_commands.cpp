// Unified second-generation command line. Legacy commands stay available
// for reading and are never selected by a pack operation.
#include "archive_output.hpp"
#include "commands.hpp"
#include "gsc_backend.hpp"
#include "gsc_commands.hpp"
#include "../../engine/common/file_io.hpp"
#include "../../engine/gpu/common/formats/gsc_viewer.hpp"
#include "../../engine/image/services/studio.hpp"
#include <fstream>
#include <iostream>

namespace mica::gsc {
namespace {
namespace fs = std::filesystem;
using Args = std::vector<std::string>;

void usage() {
    std::cout <<
        "Mica " MICA_VERSION " · GSC1 / GSA1\n"
        "  mica --version\n"
        "  mica inspect [--json] FILE\n"
        "  mica list [--json] ARCHIVE\n"
        "  mica pack [--fast] [--pixels] OUT.gsc IMAGE\n"
        "  mica pack [--fast|--cpu-jpeg] OUT.gsa PATH...\n"
        "  mica pack --batch [--fast] [--pixels] NEWDIR INPUTDIR\n"
        "  mica unpack FILE.gsc NEWIMAGE\n"
        "  mica unpack ARCHIVE.gsa NEWDIR [MEMBER...]\n"
        "  mica unpack --batch INPUTDIR NEWDIR\n"
        "  mica verify FILE\n"
        "  mica devices [--backend auto|cpu|metal|cuda]\n"
        "  pack/unpack/verify  [--backend NAME] [--jobs 1..8] [--progress] [--]\n"
        "  GSC1 默认保留原件。--pixels 仅限 PNG。inspect/list 不校验内容。\n"
        "  旧 SHC / SHPACK1 支持读取。输出必须使用新路径。\n";
}

enum class Format { gsc, gsa, shpack, shc };

Format identify(const fs::path& path) {
    std::ifstream in;
    in.rdbuf()->pubsetbuf(nullptr, 0);
    in.open(shfile::inputPath(path), std::ios::binary);
    std::string tag(4, '\0');
    check(bool(in.read(tag.data(), 4)), "Missing or truncated input");
    if (tag == "GSC1") return Format::gsc;
    if (tag == "GSA1") return Format::gsa;
    if (tag == "SHPA") return Format::shpack;
    // The SHC reader identifies the individual codec magic, including SRA1.
    check(tag.back() == '1', "Unknown Mica file signature");
    return Format::shc;
}

int metadata(const Args& args) {
    const bool list = args[1] == "list";
    size_t i = 2;
    const bool json = i < args.size() && args[i] == "--json";
    if (json) ++i;
    if (i < args.size() && args[i] == "--") ++i;
    else if (i < args.size()) check(args[i].rfind("--", 0) != 0, "Unknown metadata option");
    check(i + 1 == args.size(), "Expected [--json] FILE");
    const auto path = fs::u8path(args[i]);
    // The header parser performs the signature probe itself. Do not run a
    // buffered file read before it, or open a codec for metadata queries.
    if (const auto info = tryInspect(path)) {
        check(!list, "Use inspect for a GSC1 image");
        if (json) std::cout << inspectJson(*info) << '\n';
        else {
            std::cout << "GSC1 · " << info->record << " · method=" << info->method;
            if (info->hasOriginal()) std::cout << " · " << info->extension;
            if (info->width && info->height) std::cout << " · " << info->width << " × " << info->height;
            else std::cout << " · 尺寸未知";
            std::cout << " · " << info->original << " → " << info->packed << " B · 未校验内容\n";
        }
        return 0;
    }
    const auto format = identify(path);
    if (format == Format::gsa)
        return archiveMain({args[0], json ? "info" : "list", args[i]}, Backend::automatic);
    if (format == Format::shpack) {
        shp::cli::listArchive(path, json ? shp::cli::Listing::Json : shp::cli::Listing::Text);
        if (!json) std::cout << "SHPACK1 · 未校验内容\n";
        return 0;
    }
    check(!list && format == Format::shc, "Expected an archive");
    const auto info = shstudio::inspect(args[i].c_str(), shmode::PyramidCPU, false);
    check(info.magic, "Expected an SHC stream");
    if (json)
        std::cout << "{\"version\":1,\"format\":\"SHC\",\"contentVerified\":false,\"codec\":\""
                  << info.magic << "\",\"width\":" << info.w << ",\"height\":" << info.h
                  << ",\"alpha\":" << (info.alpha ? "true" : "false") << ",\"packed\":" << info.bytes << "}\n";
    else std::cout << "SHC · " << info.magic << " · " << info.w << " × " << info.h
                   << " · " << info.bytes << " B · 未校验像素\n";
    return 0;
}

int legacyRead(Args& args, const cli::Selection& options, Format format) {
    if (options.explicitBackend)
        check(*options.explicitBackend == Backend::automatic || *options.explicitBackend == Backend::cpu,
              "Use CPU for legacy files");
    if (format == Format::shpack) {
        std::vector<char*> argv;
        for (auto& value : args) argv.push_back(value.data());
        argv.push_back(nullptr);
        return shpack_main(int(args.size()), argv.data());
    }
    const size_t first = options.firstPath;
    check((first == 2 || (first == 3 && args[2] == "--")) &&
          args.size() - first == (args[1] == "verify" ? 1 : 2), "Expected SHC input and optional PNG output");
    const char* argv[] = {args[0].c_str(), args[1].c_str(), args[first].c_str(),
                          args[1] == "verify" ? nullptr : args.back().c_str(), nullptr};
    return sh_cli(args[1] == "verify" ? 3 : 4, argv);
}

// Follow shpack's output-first packing order for both formats. Only the
// compatibility shc parser takes the image input first.
int operate(Args& args) {
    const bool pack = args[1] == "pack";
    check(pack || args[1] == "unpack" || args[1] == "verify" || args[1] == "devices",
          "Unknown command. See mica --help");
    const cli::Selection options(args, cli::Tool::unified);
    if (args[1] == "devices") {
        check(args.size() == 2, "Expected devices [--backend NAME]");
        return cli::devices(options.request());
    }
    const size_t first = options.firstPath;
    check(first < args.size(), "Missing path or option value");
    const auto paths = args.begin() + first;
    for (auto it = paths; it != args.end(); ++it) check(!it->empty(), "Empty path or selector");
    const bool batch = std::find(args.begin()+2, paths, "--batch") != paths;
    Format format;
    if (batch) {
        check(args[1] != "verify", "--batch is for GSC1 pack and unpack");
        format = Format::gsc;
    } else if (pack) {
        auto extension = fs::u8path(*paths).extension().u8string();
        for (char& c : extension) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        check(extension == ".gsc" || extension == ".gsa", "Choose a .gsc or .gsa output");
        format = extension == ".gsc" ? Format::gsc : Format::gsa;
    } else format = identify(fs::u8path(*paths));

    if (format == Format::gsa) return archiveMain(args, options.select());
    if (format != Format::gsc) return legacyRead(args, options, format);

    check(args.size() - first == (args[1] == "verify" ? 1 : 2), "Invalid GSC1 argument count");
    if (pack) std::swap(args[first], args[first + 1]);
    // Insert an explicit format and backend so the existing GSC1 parser
    // cannot interpret a path as a legacy command. Preserve option boundaries.
    if (first == 2 || args[first - 1] != "--") args.insert(paths, "--");
    args.insert(args.begin()+2, {"gsc1", "--backend", backendKey(options.request())});
    const auto result = route(args);
    check(result.has_value(), "Invalid GSC1 command");
    return *result;
}
} // namespace

int unifiedMain(Args args) {
    try {
        if (args.size() == 2 && args[1] == "--version") {
            std::cout << "Mica " MICA_VERSION "\n";
            return 0;
        }
        if (args.size() < 2 || (args.size() == 2 && (args[1] == "--help" || args[1] == "-h"))) {
            usage();
            return 0;
        }
        if (args[1] == "inspect" || args[1] == "list") return metadata(args);
        return operate(args);
    } catch (const std::exception& e) {
        std::cerr << "Mica · " << e.what() << '\n';
        return 1;
    }
}
} // namespace mica::gsc

#ifdef __APPLE__
int main(int argc, char** argv) {
    return mica::gsc::unifiedMain({argv, argv + argc});
}
#endif
