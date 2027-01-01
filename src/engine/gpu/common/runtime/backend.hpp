#pragma once
#include "types.hpp"
#include <array>
#include <cstdlib>

namespace mica::gsc {
enum class Backend { automatic, cpu, metal, cuda };

struct Capability {
    Backend backend;
    const char* key;
    std::string name;
    bool compiled, available;
    std::string reason;
};

inline Backend parseBackend(std::string value) {
    for (char& c:value) if (c>='A' && c<='Z') c=char(c-'A'+'a');
    if (value=="auto") return Backend::automatic;
    if (value=="cpu") return Backend::cpu;
    if (value=="metal") return Backend::metal;
    if (value=="cuda" || value=="nvidia") return Backend::cuda;
    throw Error("Expected backend auto, cpu, metal or cuda");
}
inline Backend environmentBackend() {
    const char* value=std::getenv("MICA_GPU");
    return value && *value ? parseBackend(value) : Backend::automatic;
}
inline const char* backendKey(Backend backend) {
    switch (backend) {
        case Backend::cpu:return "cpu";
        case Backend::metal:return "metal";
        case Backend::cuda:return "cuda";
        default:return "auto";
    }
}
inline const char* backendName(Backend backend) {
    switch (backend) {
        case Backend::cpu:return "SPD2 CPU";
        case Backend::metal:return "Metal";
        case Backend::cuda:return "CUDA";
        default:return "auto";
    }
}
// Probe inventory only. Once a backend is selected, every error from
// initialization, kernel execution or data validation propagates as-is.
Capability capability(Backend backend);
Backend resolveBackend(Backend request);
} // namespace mica::gsc
