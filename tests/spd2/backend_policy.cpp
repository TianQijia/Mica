// Selector policy unit checks; factories below are pure test-only callbacks.
// This test does not claim device execution. Native integration tests exercise
// compiled GPU drivers separately.
#include "../../src/engine/gpu/common/runtime/backend.hpp"
#include <iostream>

using namespace mica::gsc;
int main() {
    try {
        unsigned device=0,cpu=0;
        auto openDevice=[&]{++device;};
        auto openCpu=[&]{++cpu;};
        auto unavailable=[&]{++device;throw BackendUnavailable("test setup unavailable");};
        check(initializeBackend(Backend::automatic,Backend::cuda,true,openDevice,openCpu)==Backend::cuda,
              "Available auto GPU not selected");
        check(device==1 && !cpu,"Available device opened more than once");
        check(initializeBackend(Backend::automatic,Backend::cuda,true,unavailable,openCpu)==Backend::cpu,
              "Unavailable auto GPU did not select CPU");
        check(device==2 && cpu==1,"Auto availability fallback opened unexpected backend");
        for (const auto request:{Backend::cuda,Backend::metal}) {
            bool rejected=false;
            try { (void)initializeBackend(request,request,true,unavailable,openCpu); }
            catch (const BackendUnavailable&) { rejected=true; }
            check(rejected && cpu==1,"Explicit backend silently fell back");
        }
        bool rejected=false;
        try { (void)initializeBackend(Backend::automatic,Backend::cuda,false,unavailable,openCpu); }
        catch (const BackendUnavailable&) { rejected=true; }
        check(rejected && cpu==1,"GPU-only build incorrectly fell back");
        auto internal=[&]{throw Error("test kernel/data/checksum failure");};
        rejected=false;
        try { (void)initializeBackend(Backend::automatic,Backend::cuda,true,internal,openCpu); }
        catch (const BackendUnavailable&) { throw Error("Internal error misclassified"); }
        catch (const Error&) { rejected=true; }
        check(rejected && cpu==1,"Internal error hidden by CPU fallback");
        check(initializeBackend(Backend::cpu,Backend::cpu,true,openDevice,openCpu)==Backend::cpu && cpu==2,
              "Explicit CPU selected device");
        for (unsigned total=1;total<=8;++total) {
            const auto cpuPlan=workBudget(total,true);
            check(cpuPlan.outer>=1 && cpuPlan.inner>=1 && cpuPlan.outer+cpuPlan.inner-1==total,
                  "Nested CPU workers exceed job budget");
            const auto ordinary=workBudget(total,true,false);
            const auto gpu=workBudget(total,false);
            check(ordinary.outer==total && ordinary.inner==1 && gpu.outer==total && gpu.inner==1,
                  "Ordinary/GPU pipeline lost host capacity");
            if (total==1) check(cpuPlan.outer==1 && cpuPlan.inner==1,"Single job must stay synchronous");
            if (total>=2) check(cpuPlan.inner>=2,"CPU codec not given parallel capacity");
        }
        std::cout<<"PASS backend setup policy and bounded nested job plans (test-only availability callbacks)\n";
        return 0;
    } catch(const std::exception& e) { std::cerr<<e.what()<<'\n';return 1; }
}
