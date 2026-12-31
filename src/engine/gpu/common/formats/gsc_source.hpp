#pragma once
#include "gsc_source_layout.hpp"
#include "gsc1.hpp"
#include <memory>

namespace mica::gsc {
class PngBatches;
namespace source {
// One session per CLI batch; GPU recipe construction and replay are the same
// implementation used by GSA1. The returned frames never depend on neighbours.
class Session {
    Codec& codec;
    bool fast;
    std::unique_ptr<PngBatches> batches;
public:
    explicit Session(Codec& device,bool quick=false);
    ~Session();
    void release();
    std::vector<Bytes> encode(const std::vector<Bytes>& input);
    std::vector<Bytes> decode(const std::vector<Bytes>& streams);
};
}
}
