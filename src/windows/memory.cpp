#include "../image_limits.hpp"
#include <windows.h>

namespace shlimit {
uint64_t windowsBudgetBytes() noexcept {
    MEMORYSTATUSEX state{};
    state.dwLength=sizeof(state);
    if(!GlobalMemoryStatusEx(&state))return sizeof(void*)==4?768*MiB:1536*MiB;
    // Physical headroom alone is insufficient for a 32-bit process. Leave
    // address space for stacks, DLLs, fragmented heaps and driver mappings.
    uint64_t budget=std::min(state.ullTotalPhys/2,state.ullAvailPhys/4*3);
    budget=std::min(budget,state.ullAvailPageFile/4*3);
    budget=std::min(budget,state.ullAvailVirtual/2);
    if(sizeof(void*)==4)budget=std::min(budget,1024*MiB);
    return budget;
}
} // namespace shlimit
