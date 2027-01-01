#pragma once
#include <algorithm>
#include <cstddef>
#include <vector>

namespace shp {
// Common accounting for SHPACK and GSA. One slot per file preserves
// monotonic progress for split files and out-of-order workers. The caller
// serializes updates and owns the observer.
class WeightedProgress {
    struct Slot { double weight=0, fraction=0; };
    std::vector<Slot> slots;
    double total=0, completed=0;
    int endOfWork=95;
public:
    size_t count=0, done=0;
    void reset(size_t n, int end) {
        slots.assign(n,{});
        endOfWork=end;
        total=completed=0;
        count=done=0;
    }
    void include(size_t id, double weight) {
        auto& s=slots.at(id);
        s.weight=std::max(4096.0,weight);
        total+=s.weight;
        ++count;
    }
    bool large(size_t id) const { return slots.at(id).weight>=total/64; }
    int advance(size_t id, double fraction) {
        auto& s=slots.at(id);
        fraction=std::clamp(fraction,0.0,1.0);
        if (!s.weight || fraction<=s.fraction) return -1;
        completed+=(fraction-s.fraction)*s.weight;
        s.fraction=fraction;
        if (fraction==1.0) ++done;
        return 1+int((endOfWork-1)*std::min(1.0,completed/total));
    }
};
} // namespace shp
