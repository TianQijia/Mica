#include "../../common/image_limits.hpp"
#include <windows.h>

namespace shlimit {
uint64_t windowsBudgetBytes() noexcept {
    MEMORYSTATUSEX state{};
    state.dwLength=sizeof(state);
    uint64_t budget=sizeof(void*)==4?768*MiB:1536*MiB;
    if(GlobalMemoryStatusEx(&state)){
        // Physical headroom alone is insufficient for a 32-bit process. Leave
        // address space for stacks, DLLs, fragmented heaps and driver mappings.
        budget=std::min(state.ullTotalPhys/2,state.ullAvailPhys/4*3);
        budget=std::min(budget,state.ullAvailPageFile/4*3);
        budget=std::min(budget,state.ullAvailVirtual/2);
        if(sizeof(void*)==4)budget=std::min(budget,1024*MiB);
    }
    // Read the live Win32 environment block so hosts using another CRT or
    // SetEnvironmentVariableW after loading shc.dll still control the ceiling.
    wchar_t value[32]{};
    const DWORD len=GetEnvironmentVariableW(L"SHC_MEMORY_BUDGET_MIB",value,DWORD(std::size(value)));
    if(len && len<std::size(value)){
        uint64_t n=0;
        for(DWORD i=0;i<len;++i){
            if(value[i]<L'0'||value[i]>L'9'||n>1000000)return budget;
            n=n*10+unsigned(value[i]-L'0');
        }
        if(n)budget=std::min(budget,n*MiB);
    }
    return budget;
}
} // namespace shlimit
