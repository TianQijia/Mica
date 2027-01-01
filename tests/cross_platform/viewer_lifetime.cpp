// Optional command-line lifetime probe using viewer_fixtures.py output.
// RSS includes the allocator, loaded modules and driver. It is an observation,
// not a count of live previews. Only retained payload and device limits assert.
#include "../../src/engine/gpu/common/formats/gsa1.hpp"
#include "../../src/engine/gpu/common/formats/gsc_viewer.hpp"
#include <atomic>
#include <charconv>
#include <fstream>
#include <iostream>
#include <sstream>
#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#endif

namespace {
namespace fs = std::filesystem;
using namespace mica::gsc;

struct Memory { Wide rss, peak; };

Memory sample() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS m{};
    check(GetProcessMemoryInfo(GetCurrentProcess(), &m, sizeof(m)), "GetProcessMemoryInfo failed");
    return {m.WorkingSetSize, m.PeakWorkingSetSize};
#elif defined(__APPLE__)
    mach_task_basic_info_data_t m{};
    mach_msg_type_number_t n = MACH_TASK_BASIC_INFO_COUNT;
    check(task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&m), &n)
          == KERN_SUCCESS, "task_info failed");
    return {m.resident_size, m.resident_size_max};
#else
    std::ifstream status("/proc/self/status");
    std::string line;
    Memory m{};
    while (std::getline(status, line)) {
        if (line.rfind("VmRSS:", 0) == 0) std::istringstream(line.substr(6)) >> m.rss;
        if (line.rfind("VmHWM:", 0) == 0) std::istringstream(line.substr(6)) >> m.peak;
    }
    check(m.rss && m.peak, "Cannot sample /proc/self/status");
    return {m.rss * 1024, m.peak * 1024};
#endif
}

enum class Action { close, stale, cancel };

void run(const fs::path& root, Backend backend, unsigned cycles) {
    const auto path = root / "legacy.gsa";
    const auto start = sample();
    Wide warm = 0;
    size_t peakDevice = 0;
    std::atomic<Wide> generation{0};
    for (unsigned i = 0; i < cycles; ++i) {
        // Reopen the index every cycle. No preview or image cache crosses a request.
        auto index = gsa1::visit(path, [](const auto&) {}, [](size_t, const auto&) {});
        auto task = [&](const char* name, bool archive, U width, Action action = Action::close) {
            Usage usage{};
            ReadOptions opt;
            opt.usage = &usage;
            opt.jobs = 4;
            opt.backend = backend;
            opt.maxBytes = 256u << 10;
            const Wide ticket = ++generation;
            opt.cancelled = [&] { return generation.load() != ticket; };
            if (archive) {
                opt.expectedIndex = index.indexSha256;
                opt.requireSelection = true;
                opt.progress = [&](size_t done, size_t total) {
                    check(done == 1 && total == 1, "Unexpected fixture batch count");
                    if (action == Action::cancel) ++generation; // after batch decode
                };
            }
            Preview image;
            bool cancelled = false;
            try {
                image = archive ? gsa1::preview(path, name, opt) : preview(root / name, opt);
            } catch (const Cancelled&) {
                cancelled = true;
            }
            check(cancelled == (action == Action::cancel), "Wrong cancellation outcome");
            check(usage.peakDeviceBytes <= usage.deviceBudget, "Exceeded device budget");
            if (width) {
                check(usage.backend == backend, "Unexpected image backend");
                check(backend == Backend::cpu || usage.peakDeviceBytes, "Missing device usage");
            }
            peakDevice = std::max(peakDevice, usage.peakDeviceBytes);
            const auto bytes = image.data.size();
            if (!cancelled) {
                check(bytes && bytes <= opt.maxBytes, "Invalid retained payload");
                if (width) check(image.pixels() && image.width == width, "Unexpected raster");
                else check(image.originalVerified && !image.pixels(), "Expected verified original");
                // A newer selection wins between worker completion and presentation.
                if (action == Action::stale) ++generation;
                check(opt.cancelled() == (action == Action::stale), "Wrong generation");
            } else check(!bytes && opt.cancelled(), "Cancelled request returned a result");
            image.release();
            check(!image.data.capacity() && !image.pixels() && !image.originalVerified,
                  "Released preview retained storage or state");
            const auto m = sample();
            const char* outcome = cancelled ? "cancelled" : action == Action::stale ? "stale" : "closed";
            std::cout << "{\"cycle\":" << i+1 << ",\"task\":\"" << name
                      << "\",\"outcome\":\"" << outcome << "\",\"backend\":\"" << backendKey(usage.backend)
                      << "\",\"payloadBytes\":" << bytes << ",\"retainedBytes\":" << image.data.capacity()
                      << ",\"peakDeviceBytes\":" << usage.peakDeviceBytes
                      << ",\"deviceBudget\":" << usage.deviceBudget << ",\"rssBytes\":" << m.rss
                      << ",\"peakWorkingSetBytes\":" << m.peak << "}\n";
        };
        task("images/a.png", true, 257);
        task("images/b.png", true, 259, Action::stale);
        task("images/a.png", true, 257);
        task("images/b.png", true, 259, Action::cancel);
        task("images/photo.jpg", true, 0);
        task("pixels.gsc", false, 257);
        task("rgb.tiff.gsc", false, 0);
        if (!i) warm = sample().rss;
    }
    const auto end = sample();
    std::cout << "{\"result\":\"pass\",\"cycles\":" << cycles << ",\"backend\":\""
              << backendKey(backend) << "\",\"rssStartBytes\":" << start.rss
              << ",\"rssAfterFirstCycleBytes\":" << warm << ",\"rssEndBytes\":" << end.rss
              << ",\"rssDeltaAfterFirstCycleBytes\":" << int64_t(end.rss)-int64_t(warm)
              << ",\"peakWorkingSetBytes\":" << end.peak << ",\"peakDeviceBytes\":" << peakDevice << "}\n";
}
} // namespace

int main(int argc, char** argv) {
    using namespace mica::gsc;
    try {
        check(argc == 4, "Expected fixture root, cpu|cuda|metal and cycle count");
        const Backend backend = parseBackend(argv[2]);
        check(backend != Backend::automatic, "Choose an explicit backend");
        unsigned cycles = 0;
        const auto end = argv[3] + std::strlen(argv[3]);
        const auto parsed = std::from_chars(argv[3], end, cycles);
        check(parsed.ec == std::errc{} && parsed.ptr == end && cycles, "Invalid cycle count");
        run(fs::u8path(argv[1]), backend, cycles);
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
