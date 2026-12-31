#include "../../src/engine/gpu/common/runtime/mixed_prepared.hpp"
#include <cassert>
#include <atomic>
#include <iostream>
#include <thread>
#include <vector>

using namespace mica::gsc;
struct Result {size_t index;bool fallback=false;};
int main(){
    const auto owner=std::this_thread::get_id();
    std::promise<void> started,release;
    auto startedFuture=started.get_future();auto released=release.get_future();
    std::atomic<bool> running{false};
    std::vector<size_t> ordered;
    const auto stats=mixed::run(8,3,12,
        [](size_t i){return i==0||i==2||i==5;},
        [](size_t i){return i==5?size_t(20):size_t(4);},
        [&](size_t i){
            assert(std::this_thread::get_id()!=owner);
            if(i==0){
                running=true;started.set_value();
                assert(released.wait_for(std::chrono::seconds(5))==std::future_status::ready);
                running=false;
            }
            return Result{i,i==2};
        },
        [&](size_t i,std::optional<Result> prior){
            assert(std::this_thread::get_id()==owner);
            if(i==1){
                assert(startedFuture.wait_for(std::chrono::seconds(5))==std::future_status::ready);
                assert(running);release.set_value();
            }
            if(i==2)assert(prior&&prior->fallback);
            return Result{i};
        },[](const Result& r){return r.fallback;},
        [&](size_t i,Result r){assert(std::this_thread::get_id()==owner&&i==r.index);ordered.push_back(i);});
    assert((ordered==std::vector<size_t>{0,1,2,3,4,5,6,7}));
    assert(stats.cpuTasks==3&&stats.gpuTasks==6&&stats.gpuWhileCpu>=1);
    assert(stats.peakBytes==20&&stats.peakItems<=3&&stats.peakCpu<=2);
    auto serial=mixed::run(3,1,16,[](size_t i){return i==0;},[](size_t){return 4;},
        [&](size_t i){assert(std::this_thread::get_id()!=owner);return Result{i};},
        [&](size_t i,std::optional<Result>){assert(std::this_thread::get_id()==owner);return Result{i};},
        [](const Result&){return false;},[](size_t,Result){});
    assert(serial.peakItems==1&&serial.gpuWhileCpu==0&&serial.peakCpu==1);
    bool threw=false;
    try{
        (void)mixed::run(2,2,16,[](size_t){return true;},[](size_t){return 4;},
            [](size_t){throw std::runtime_error("expected");return Result{0};},
            [](size_t i,std::optional<Result>){return Result{i};},
            [](const Result&){return false;},[](size_t,Result){});
    }catch(const std::runtime_error&){threw=true;}
    assert(threw);
    std::promise<void> cpuStarted,cpuRelease,writerStarted,writerRelease;
    auto cs=cpuStarted.get_future(),cr=cpuRelease.get_future(),ws=writerStarted.get_future(),wr=writerRelease.get_future();
    std::atomic<bool> cpuActive{false},writerActive{false};
    ordered.clear();
    const auto prepared=mixed::runPrepared(3,4,12,[](size_t i){return i==0;},[](size_t){return 4;},
        [&](size_t i){
            assert(std::this_thread::get_id()!=owner);cpuActive=true;cpuStarted.set_value();
            assert(cr.wait_for(std::chrono::seconds(5))==std::future_status::ready);
            cpuActive=false;return Result{i};
        },
        [&](size_t i){
            assert(std::this_thread::get_id()!=owner);
            if(i==2)assert(ws.wait_for(std::chrono::seconds(5))==std::future_status::ready);
            return Result{i};
        },
        [&](size_t i,std::optional<Result> prior){
            assert(std::this_thread::get_id()==owner&&prior);
            if(i==1){
                assert(cs.wait_for(std::chrono::seconds(5))==std::future_status::ready&&cpuActive);
                cpuRelease.set_value();
            }else{
                assert(writerActive);writerRelease.set_value();
            }
            return Result{i};
        },[](const Result&){return false;},
        [&](size_t i,Result r){
            assert(std::this_thread::get_id()!=owner&&i==r.index);
            if(i==0){
                writerActive=true;writerStarted.set_value();
                assert(wr.wait_for(std::chrono::seconds(5))==std::future_status::ready);
                writerActive=false;
            }
            ordered.push_back(i);
        });
    assert((ordered==std::vector<size_t>{0,1,2}));
    assert(prepared.cpuTasks==1&&prepared.prepTasks==2&&prepared.writerTasks==3);
    assert(prepared.gpuWhileCpu>=1&&prepared.gpuWhileWriter>=1&&prepared.peakWorkers<=2&&prepared.peakBytes==12);
    mixed::report("prepared-test",prepared);
    mixed::report("scheduler-test",stats);
    std::cout<<"Mixed scheduler: CPU/GPU overlap, ordered sink, budget/worker limits, fallback and exceptions passed\n";
}
