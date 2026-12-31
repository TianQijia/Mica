#include "gsc_commands.hpp"
#include "archive_output.hpp"
#include "../../engine/archive/container/jobs.hpp"
#include "../../engine/archive/container/progress.hpp"
#include "../../engine/gpu/common/formats/gsa1.hpp"
#include "../../engine/gpu/common/runtime/driver.hpp"
#include <iostream>

namespace mica::gsc {
namespace {
namespace fs = std::filesystem;
using std::string;
using std::vector;
using shp::progress;

void reportBuffers(const gsa1::Summary& info) {
    std::cout << " · " << (info.budget?backend:"CPU-only") << " 缓冲峰值 " << info.peak << " / " << info.budget << " B\n";
}

void list(const fs::path& path, bool json, bool tsv) {
    auto& out=std::cout;
    auto begin=[&](const gsa1::Summary& info) {
        if (tsv) out << info.original << '\t' << info.packed << '\t' << info.entries << '\n';
        if (json) out << "{\"version\":1,\"format\":\"GSA1\",\"original\":" << info.original
                      << ",\"packed\":" << info.packed << ",\"blocks\":" << info.blocks
                      << ",\"storedAccounting\":\"proportional\",\"entries\":[";
    };
    auto entry=[&](size_t i,const gsa1::Member& e) {
        const char* kind = e.directory ? "dir" : e.originalPng ? "store" : e.originalBmp ? "store-BMP" :
                           e.jpeg ? "JER1-CPU" : e.tiff?"GSC1-TIFF":e.bmp ? "GSC1-BMP" : e.png ? "GSC1-PNG" :
                           e.legacyBytes&&(e.cpuCompressed||e.cpuStored)?"CPU/GPU-mixed":
                           e.cpuCompressed&&e.cpuStored?"CPU-ZSTD+STORE":
                           e.cpuCompressed?"CPU-ZSTD":e.cpuStored?"CPU-STORE":"GSC1";
        const char* codec = e.directory || e.originalPng || e.originalBmp || (e.cpuStored&&!e.cpuCompressed&&!e.legacyBytes) ? "" : kind;
        if (tsv) {
            out << e.size << '\t' << e.stored << '\t' << kind << '\t' << codec
                << "\t0\t0\t0\t" << e.name << '\n';
        } else if (json) {
            if (i) out << ',';
            out << "{\"id\":" << i << ",\"path\":" << shp::quoted(e.name)
                << ",\"size\":" << e.size << ",\"stored\":" << e.stored
                << ",\"kind\":\"" << kind << "\",\"width\":0,\"height\":0,\"mode\":"
                << e.mode << ",\"sha256\":\"" << shp::hex(e.hash)
                << "\",\"depth\":0,\"parents\":[],\"layers\":[]";
            if (*codec) out << ",\"codec\":\"" << codec << '"';
            out << '}';
        } else {
            out << '#' << i << "  " << kind << "  " << e.size << " → " << e.stored
                << "  " << e.name << '\n';
        }
    };
    const auto info=gsa1::visit(path,begin,entry);
    if (json) out << "]}\n";
    else if (!tsv) out << "GSA1 · " << info.entries << " 项 · " << info.original
                       << " → " << info.packed << " B\n";
}
} // namespace

int archiveMain(const vector<string>& args) {
    try {
        check(args.size() >= 3, "Expected a GSA1 command and filename");
        const string& op = args[1];
        if (op == "info" || op == "list") {
            const bool tsv = op == "list" && args.size() == 4 && args[2] == "--tsv";
            check(args.size() == 3 || tsv, "Expected one GSA1 file");
            list(fs::u8path(args.back()), op == "info", tsv);
            return 0;
        }
        const bool writing = op == "pack", verify = op == "verify";
        check(writing || verify || op == "unpack", "Unsupported GSA1 operation");
        size_t i = 2;
        unsigned jobs = shjobs::automatic();
        bool requested = false, fast = false,cpuJpeg=false;
        while (i < args.size() && args[i].rfind("--", 0) == 0) {
            const auto& flag = args[i++];
            if (flag == "--") break;
            if (flag == "--progress") progress.enable();
            else if (flag == packFlag) {
                check(!requested, "Repeated GSA1 backend option");
                requested = true;
            }
            else if (flag == "--fast") {
                check(writing && !fast, "Use --fast once when packing GSA1");
                fast = true;
            } else if(flag=="--cpu-jpeg"){
                check(writing&&!cpuJpeg,"Use --cpu-jpeg once when packing GSA1");cpuJpeg=true;
            } else if (flag == "--jobs" && i < args.size()) jobs = shp::number(args[i++], shjobs::limit);
            else throw Error("Unknown or incomplete GSA1 option: " + flag);
        }
        const size_t count = args.size() - i;
        if (writing) {
            check(requested && count >= 2 && !(fast&&cpuJpeg), "Expected GSA1 pack [--fast|--cpu-jpeg] OUT PATH...");
            const auto start = args.begin() + vector<string>::difference_type(i + 1);
            const auto info=gsa1::pack(fs::u8path(args[i]),vector<string>(start,args.end()),jobs,fast,cpuJpeg);
            std::cout << "GSA1 · " << info.entries << " 项 · " << info.blocks
                      << " 个批次 · " << info.original << " → " << info.packed << " B";
            reportBuffers(info);
            return 0;
        }
        check(verify ? count == 1 : (count == 2 || count == 3), "Invalid GSA1 arguments");
        if (!verify) check(!args[i + 1].empty() && (count == 2 || !args[i + 2].empty()),
                           "Empty GSA1 destination or selector");
        const auto info=gsa1::restore(fs::u8path(args[i]),verify ? fs::path{} : fs::u8path(args[i+1]),
                                      count==3 ? args[i+2] : "",jobs);
        std::cout << (verify ? "GSA1 · 全部内容校验通过" : "GSA1 · 解压并校验通过");
        reportBuffers(info);
        return 0;
    } catch (const std::exception& e) {
        progress.finishLine();
        std::cerr << "Mica Archive · " << e.what() << '\n';
        return 1;
    }
}
} // namespace mica::gsc
