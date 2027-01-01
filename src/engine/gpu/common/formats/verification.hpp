#pragma once
#include "viewer.hpp"

namespace mica::gsc {
using OriginalDigest = std::array<Byte,32>;

// One SHA chain is serial. Prefer system SHA for a few long inputs.
// Residency avoids the second copy and makes smaller groups worthwhile.
inline bool deviceDigestCandidate(const ReadOptions& task,size_t count,size_t longest,Wide bytes,
                                  bool resident=false) {
    if (!count || task.digests==DigestPolicy::cpu) return false;
    if (task.digests==DigestPolicy::gpu) return true;
    if (task.backend==Backend::cpu) return false;
    return resident ? count>=64 && longest<=65536 && bytes>=65536
                    : count>=512 && longest<=16384 && bytes>=262144;
}

std::vector<OriginalDigest> deviceDigests(Codec& codec, Device base, size_t available,
                                          const std::vector<std::array<U,2>>& spans,
                                          const ReadOptions& task, bool resident=true);

// Complete independent messages only. Calling thread owns the codec.
// Returned digests are in input order. Split entries use streaming SHA.
std::vector<OriginalDigest> originalDigests(Codec& codec, const std::vector<View>& inputs,
                                            const ReadOptions& task);
} // namespace mica::gsc
