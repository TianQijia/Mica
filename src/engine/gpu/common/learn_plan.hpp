#pragma once
#include "learn.hpp"
#include <algorithm>
#include <cstring>

namespace shlearn {
// One job accumulates a partial normal equation for one context. Preserve
// the bin order and the reduction boundaries across all compute backends.
struct Job { uint32_t first,n,model; };
struct Span { uint32_t start,count; };
static_assert(sizeof(Job)==12 && sizeof(Span)==8);
struct Plan {
    std::vector<Job> jobs;
    Span spans[contexts]{};
    uint32_t total=0;

    explicit Plan(const Bins& bins) {
        constexpr uint32_t chunk=128, maxRows=2000000;
        for (unsigned i=0; i<contexts; ++i) {
            if (bins[i].size()>maxRows-total) { total=0; return; }
            const auto count=uint32_t(bins[i].size());
            spans[i]={uint32_t(jobs.size()),(count+chunk-1)/chunk};
            for (uint32_t k=0; k<count; k+=chunk)
                jobs.push_back({total+k,std::min(chunk,count-k),i});
            total+=count;
        }
    }
    static void copyRows(const Bins& bins,void* buffer) {
        auto dst=static_cast<Row*>(buffer);
        for (auto& bin:bins) if (!bin.empty()) {
            std::memcpy(dst,bin.data(),bin.size()*sizeof(Row));
            dst+=bin.size();
        }
    }
};
}
