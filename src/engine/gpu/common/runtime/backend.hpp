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
// Inventory is sufficient for the ordinary selector; the devices command
// additionally checks context/module readiness without processing user data.
Capability capability(Backend backend,bool checkSetup=false);
Backend resolveBackend(Backend request);

// Testable policy boundary: only typed setup-unavailability can select the
// available CPU in auto mode. The real backend operation runs after this
// function, so a codec/data/checksum error is never intercepted.
template<class OpenDevice,class OpenCpu>
Backend initializeBackend(Backend request,Backend candidate,bool cpuCompiled,
                          OpenDevice openDevice,OpenCpu openCpu) {
    if (candidate==Backend::cpu) {
        check(cpuCompiled,"CPU backend not compiled");
        openCpu();
        return candidate;
    }
    check(candidate==Backend::metal||candidate==Backend::cuda,"Invalid backend candidate");
    try { openDevice(); }
    catch (const BackendUnavailable&) {
        if (request!=Backend::automatic || !cpuCompiled) throw;
        openCpu();
        return Backend::cpu;
    }
    return candidate;
}

// The pipeline budget includes its invoking codec owner. Parallel region
// workers created by the CPU codec must be charged separately; a GPU
// relies only on its outer host pipeline. Rare GPU -> CPU initialization
// fallback takes one inner worker under the original pipeline budget.
struct WorkBudget { unsigned outer,inner; };
inline constexpr WorkBudget budgetForInner(unsigned total,unsigned inner) {
    return {total-inner+1,inner};
}
inline constexpr WorkBudget workBudget(unsigned total,bool cpuExpected,bool imageWork=true) {
    if (!cpuExpected || !imageWork) return {total,1};
    const unsigned inner=total==2 ? 2u : (total+1)/2;
    return budgetForInner(total,inner);
}
inline WorkBudget workBudget(unsigned total,Backend request,bool imageWork=true) {
    check(total>0,"Invalid codec job budget");
    if (!imageWork) return {total,1};
    return workBudget(total,resolveBackend(request)==Backend::cpu,true);
}
} // namespace mica::gsc
