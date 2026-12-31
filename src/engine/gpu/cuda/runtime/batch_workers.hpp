#pragma once
#include <algorithm>
#include <atomic>
#include <future>
#include <vector>

namespace mica::cuda {
template<class Fn> void parallel(size_t count, unsigned jobs, Fn fn) {
    if (count < 2 || jobs == 1) {
        for (size_t i = 0; i < count; ++i) fn(i);
        return;
    }
    std::atomic<size_t> next{0};
    std::atomic<bool> stopped{false};
    auto work = [&] {
        try {
            while (!stopped) {
                const size_t i = next++;
                if (i >= count) break;
                fn(i);
            }
        } catch (...) { stopped = true; throw; }
    };
    // Future destruction joins outstanding reads/writes before their buffers
    // and the exclusive stage can be released, also on the first failure.
    std::vector<std::future<void>> others;
    for (size_t i = 1; i < std::min<size_t>(jobs, count); ++i)
        others.push_back(std::async(std::launch::async, work));
    work();
    for (auto& f : others) f.get();
}
}
