// Standalone throughput measurement for the Metal GSC1 API.
// Each worker owns a context and command queue. No product flags are added.
#include "src/engine/gpu/common/formats/gsc1.hpp"
#include <atomic>
#include <chrono>
#include <future>
#include <iostream>
#include <memory>

using namespace mica::gsc;
using Clock = std::chrono::steady_clock;

struct Image {
    U w, h, channels;
    Bytes pixels, packet, restored;
};

int main() {
    std::vector<Image> images;
    U header[3];
    while (std::cin.read(reinterpret_cast<char*>(header), sizeof(header))) {
        Image im{header[0], header[1], header[2], {}, {}, {}};
        size_t size = size_t(im.w) * im.h * im.channels;
        check((im.channels == 3 || im.channels == 4) && im.w && im.h &&
              im.w <= 16384 && im.h <= 16384 && size <= (512u << 20), "Bad test input");
        im.pixels.resize(size);
        check(bool(std::cin.read(reinterpret_cast<char*>(im.pixels.data()), size)), "Short raster");
        images.push_back(std::move(im));
    }
    check(images.size() == 156 && !std::cin.gcount(), "Expected 12 images per group");
    std::stable_sort(images.begin(), images.end(), [](const Image& a, const Image& b) {
        return a.pixels.size() > b.pixels.size();
    });
    std::vector<std::unique_ptr<Codec>> workers;
    for (int i = 0; i < 4; ++i) workers.emplace_back(std::make_unique<Codec>());
    std::cout << "mode,queues,run,images,output_bytes,encode_ms,decode_ms" << std::endl;
    for (auto preset : {Preset::normal, Preset::fast}) {
        const char* mode = preset == Preset::normal ? "gsc1" : "gsc1-fast";
        auto measure = [&](int count, bool encode) {
            std::atomic<size_t> cursor{0};
            auto process = [&](int k) {
                auto& codec = *workers[k];
                for (;;) {
                    size_t i = cursor.fetch_add(1, std::memory_order_relaxed);
                    if (i >= images.size()) break;
                    auto& im = images[i];
                    auto view = encode
                        ? codec.encodeImage(im.pixels.data(), im.w, im.h, im.channels, 0, preset)
                        : codec.decodeImage(im.packet.data(), im.packet.size());
                    auto& dest = encode ? im.packet : im.restored;
                    dest.assign(view.data, view.data + view.size);
                }
            };
            std::vector<std::future<void>> futures;
            auto start = Clock::now();
            for (int k = 1; k < count; ++k)
                futures.push_back(std::async(std::launch::async, process, k));
            process(0);
            for (auto& f : futures) f.get();
            return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        };
        size_t previous = 0;
        for (int run = 0; run <= 6; ++run) {
            for (int i = 0; i < 3; ++i) {
                int count = 1 << ((i + run) % 3);
                double enc = measure(count, true);
                double dec = measure(count, false);
                size_t bytes = 0;
                for (auto& im : images) {
                    check(im.pixels == im.restored, "Pixel mismatch");
                    bytes += im.packet.size();
                }
                check(!previous || previous == bytes, "Output size changed");
                previous = bytes;
                if (run) std::cout << mode << ',' << count << ',' << run << ',' << images.size()
                                   << ',' << bytes << ',' << enc << ',' << dec << std::endl;
            }
        }
    }
}
