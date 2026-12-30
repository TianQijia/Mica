#pragma once
// Shared by the desktop tools and native decoder. Metadata validity must
// never depend on which machine happens to be listing an archive.
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string>
#if defined(__APPLE__) && !defined(__EMSCRIPTEN__)
#include <mach/mach.h>
#include <sys/sysctl.h>
#endif

namespace shlimit {
constexpr uint64_t MiB=1ull<<20;
constexpr uint64_t maxSide=32768;
constexpr uint64_t maxPixels=1ull<<28;
constexpr uint64_t overhead=128*MiB;
constexpr uint64_t perPixel=32; // RGBA, samples, predictors, encoded/decoded and filter buffers
constexpr bool dimensions(uint64_t w,uint64_t h) noexcept {
    return w && h && w<=maxSide && h<=maxSide && w*h<=maxPixels;
}
constexpr uint64_t estimate(uint64_t area,uint64_t fileBytes=0) noexcept {
    // Only called with validated area and file length (at most 512 MiB).
    return overhead+perPixel*area+2*fileBytes;
}
#if defined(_WIN32)
uint64_t windowsBudgetBytes() noexcept;
#endif
inline uint64_t budgetBytes() noexcept {
    uint64_t budget=1536*MiB; // conservative fallback if OS telemetry is unavailable
#if defined(_WIN32)
    budget=windowsBudgetBytes();
#elif defined(__APPLE__) && !defined(__EMSCRIPTEN__)
    uint64_t physical=0;
    size_t len=sizeof(physical);
    if(sysctlbyname("hw.memsize",&physical,&len,nullptr,0)==0 && physical){
        budget=std::min(physical/4,budget);
        vm_statistics64_data_t vm{};
        mach_msg_type_number_t count=HOST_VM_INFO64_COUNT;
        const auto host=mach_host_self();
        auto ok=host_statistics64(host,HOST_VM_INFO64,reinterpret_cast<host_info64_t>(&vm),&count);
        mach_port_deallocate(mach_task_self(),host);
        if(ok==KERN_SUCCESS){
            // Free already includes speculative pages. Do not add purgeable,
            // file-backed or inactive pages a second time. Leave headroom
            // for other applications and for non-reclaimable inactive pages.
            uint64_t available=(uint64_t(vm.free_count)+vm.inactive_count)*vm_page_size;
            int pressure=0;len=sizeof(pressure);
            sysctlbyname("kern.memorystatus_vm_pressure_level",&pressure,&len,nullptr,0);
            const uint64_t fraction=pressure>=4?1:pressure>=2?2:3;
            budget=std::min(physical/2,available/4*fraction);
        }
    }
#endif
#if !defined(_WIN32)
    // Optional process-level ceiling for reproducible tests or a shared host.
    // Never allow an override to raise the OS-derived allowance.
    if(const char* s=std::getenv("SHC_MEMORY_BUDGET_MIB");s && *s){
        uint64_t n=0;
        for(;*s;++s){
            if(*s<'0'||*s>'9'||n>1000000)return budget;
            n=n*10+unsigned(*s-'0');
        }
        if(n)budget=std::min(budget,n*MiB);
    }
#endif
    return budget;
}
constexpr uint64_t forBudget(uint64_t budget,uint64_t fileBytes=0) noexcept {
    if(budget<=overhead||fileBytes>(budget-overhead)/2)return 0;
    return std::min(maxPixels,(budget-overhead-2*fileBytes)/perPixel);
}
inline uint64_t pixelLimit(uint64_t fileBytes=0) noexcept {
    return forBudget(budgetBytes(),fileBytes);
}
inline bool fits(uint64_t w,uint64_t h,uint64_t fileBytes=0) noexcept {
    return dimensions(w,h)&&w*h<=pixelLimit(fileBytes);
}
inline std::string reason(uint64_t w,uint64_t h,uint64_t fileBytes=0){
    auto size=std::to_string(w)+" × "+std::to_string(h);
    if(!dimensions(w,h))return size+" 超过格式范围，单边最多 32768，总计最多 268435456 像素";
    auto budget=budgetBytes();
    return size+" 超过可用内存预算，预计 "+std::to_string((estimate(w*h,fileBytes)+MiB-1)/MiB)+
        " MiB，当前预算 "+std::to_string(budget/MiB)+" MiB。请释放内存后重试";
}
inline std::string summary(){
    const auto b=budgetBytes();
    return "可用内存预算 "+std::to_string(b/MiB)+" MiB · 当前最多约 "+std::to_string(forBudget(b))+
        " 像素（未扣文件缓冲） · 单边最多 32768 · 输入文件最多 512 MiB";
}
}
