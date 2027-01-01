#pragma once
#include "mixed_ordered.hpp"
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <queue>
#include <thread>
#include <type_traits>
#include <vector>

namespace mica::gsc::mixed {
// Notify the owner when any future is ready. Keep a generation to avoid
// losing completions that arrive while inspecting the window.
class Completions {
    std::mutex gate;
    std::condition_variable ready;
    size_t epoch=0;
public:
    size_t generation() {
        std::lock_guard<std::mutex> lock(gate);
        return epoch;
    }
    void signal() {
        {std::lock_guard<std::mutex> lock(gate);++epoch;}
        ready.notify_one();
    }
    void wait(size_t seen) {
        std::unique_lock<std::mutex> lock(gate);
        ready.wait(lock,[&]{return epoch!=seen;});
    }
};
// Fixed-size host worker pool. The admitted packet window, not this queue,
// bounds bytes; tasks are submitted only for a reserved packet.
class HostPool {
    Completions& completed;
    std::vector<std::thread> workers;
    std::queue<std::function<void()>> tasks;
    std::mutex mutex;
    std::condition_variable changed;
    bool stop=false;
    void shutdown(){
        {std::lock_guard<std::mutex> lock(mutex);stop=true;}
        changed.notify_all();
        for(auto& t:workers)if(t.joinable())t.join();
    }
public:
    HostPool(size_t count,Completions& signal):completed(signal){
        try{
            for(size_t i=0;i<count;++i)workers.emplace_back([this]{
                for(;;){
                    std::function<void()> task;
                    {std::unique_lock<std::mutex> lock(mutex);
                    changed.wait(lock,[&]{return stop||!tasks.empty();});
                    if(stop&&tasks.empty())return;
                    task=std::move(tasks.front());tasks.pop();}
                    task();
                    completed.signal();
                }
            });
        }catch(...){shutdown();throw;}
    }
    ~HostPool(){shutdown();}
    HostPool(const HostPool&)=delete;
    HostPool& operator=(const HostPool&)=delete;
    template<class Job>auto submit(Job job){
        using Result=std::invoke_result_t<Job>;
        auto task=std::make_shared<std::packaged_task<Result()>>(std::move(job));
        auto future=task->get_future();
        {std::lock_guard<std::mutex> lock(mutex);tasks.emplace([task]{(*task)();});}
        changed.notify_one();return future;
    }
};

// For mixed archives, reserve a prep slot separately from full CPU recipe
// tasks whenever the job budget allows. An ordered writer gets its own
// thread with jobs>=3. The caller owns all device callbacks, and never needs
// to perform file reads or wait on a preceding CPU result if a prepared
// GPU packet is ready. The writer's packet remains charged until completion.
template<class IsCpu,class Charge,class Cpu,class Prepare,class Gpu,class NeedsGpu,class Sink,class CpuFallback,class NeedsCpu>
Stats runPreparedWithFallback(size_t count,unsigned jobs,size_t maxBytes,IsCpu isCpu,Charge charge,
                  Cpu cpu,Prepare prepare,Gpu gpu,NeedsGpu needsGpu,Sink sink,
                  CpuFallback cpuFallback,NeedsCpu needsCpu){
    using Result=decltype(cpu(size_t(0)));
    enum State {cpuPending,prepPending,cpuRunning,prepRunning,gpuPending,ready};
    struct Node {
        size_t index,bytes;State state;
        std::future<Result> future;std::optional<Result> result;
        Node(size_t i,size_t n,State s):index(i),bytes(n),state(s){}
    };
    if(!jobs||!maxBytes)throw std::runtime_error("Invalid mixed scheduling limits");
    const bool asyncWrite=jobs>=3;
    const size_t workers=jobs>1?jobs-(asyncWrite?2:1):1;
    const size_t itemLimit=jobs>1?size_t(jobs)+1:1;
    bool hasPrep=false;
    for(size_t i=0;i<count&&!hasPrep;++i)hasPrep=!isCpu(i);
    const size_t cpuLimit=hasPrep&&workers>1?workers-1:workers;
    using Clock=std::chrono::steady_clock;
    const auto elapsed=[](Clock::time_point start) {
        return size_t(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-start).count());
    };
    Stats stats;
    // Only one writer updates writerUs. Its future joins before reading it.
    auto emit=[&](size_t i,Result result) {
        const auto start=Clock::now();
        sink(i,std::move(result));
        stats.writerUs+=elapsed(start);
    };
    Completions completions;
    HostPool pool(workers,completions);
    std::unique_ptr<HostPool> writerPool;
    if(asyncWrite)writerPool=std::make_unique<HostPool>(1,completions);
    std::future<void> writer;
    size_t writingBytes=0,next=0,reserved=0,activeCpu=0,activePrep=0;
    std::deque<Node> window;
    while(next<count||!window.empty()||writer.valid()){
        const size_t generation=completions.generation();
        if(writer.valid()&&writer.wait_for(std::chrono::seconds(0))==std::future_status::ready){
            writer.get();reserved-=writingBytes;writingBytes=0;
        }
        while(next<count&&window.size()+size_t(writer.valid())<itemLimit){
            const size_t bytes=std::max(size_t(1),size_t(charge(next)));
            if((!window.empty()||writer.valid())&&(reserved>maxBytes||bytes>maxBytes-reserved))break;
            window.emplace_back(next,bytes,isCpu(next)?cpuPending:prepPending);
            reserved+=bytes;++next;
            stats.peakBytes=std::max(stats.peakBytes,reserved);
            stats.peakItems=std::max(stats.peakItems,window.size()+size_t(writer.valid()));
        }
        for(auto& n:window)if((n.state==cpuRunning||n.state==prepRunning)&&
            n.future.wait_for(std::chrono::seconds(0))==std::future_status::ready){
            const bool prep=n.state==prepRunning;
            n.result.emplace(n.future.get());
            if(prep)--activePrep;else --activeCpu;
            n.state=prep||needsGpu(*n.result)?gpuPending:ready;
        }
        // Always reserve preparation capacity for GPU input before admitting
        // expensive independent CPU-only codec work.
        // Permit a second independent read when a CPU slot remains for
        // ordinary blocks. Each packet is already charged to the window.
        const size_t prepLimit=workers>=3?2:1;
        for(auto& n:window)if(n.state==prepPending&&activePrep<prepLimit&&activeCpu+activePrep<workers){
            n.future=pool.submit([&,i=n.index]{return prepare(i);});n.state=prepRunning;
            ++activePrep;++stats.prepTasks;
        }
        for(auto& n:window)if(n.state==cpuPending&&activeCpu<cpuLimit&&activeCpu+activePrep<workers){
            if(n.result){
                auto prior=std::move(*n.result);n.result.reset();
                n.future=pool.submit([&,i=n.index,prior=std::move(prior)]() mutable{
                    return cpuFallback(i,std::move(prior));
                });
            }else n.future=pool.submit([&,i=n.index]{return cpu(i);});
            n.state=cpuRunning;
            ++activeCpu;++stats.cpuTasks;stats.peakCpu=std::max(stats.peakCpu,activeCpu);
        }
        stats.peakWorkers=std::max(stats.peakWorkers,activeCpu+activePrep);
        bool drained=false;
        while(!window.empty()&&window.front().state==ready&&!writer.valid()){
            auto& n=window.front();
            if(asyncWrite){
                writingBytes=n.bytes;
                writer=writerPool->submit([&,i=n.index,result=std::move(*n.result)]() mutable{
                    emit(i,std::move(result));
                });
                ++stats.writerTasks;
            }else{emit(n.index,std::move(*n.result));reserved-=n.bytes;}
            window.pop_front();drained=true;
        }
        if(drained)continue;
        auto it=std::find_if(window.begin(),window.end(),[](const Node& n){return n.state==gpuPending;});
        if(it!=window.end()&&(jobs>1||!(activeCpu+activePrep))){
            ++stats.gpuTasks;if(activeCpu)++stats.gpuWhileCpu;
            if(activePrep)++stats.gpuWhilePrep;
            if(writer.valid())++stats.gpuWhileWriter;
            const auto start=Clock::now();
            auto result=gpu(it->index,std::move(it->result));
            const auto time=elapsed(start);
            stats.ownerUs+=time;
            stats.ownerMaxUs=std::max(stats.ownerMaxUs,time);
            it->result.emplace(std::move(result));it->state=needsCpu(*it->result)?cpuPending:ready;continue;
        }
        if(activeCpu || activePrep || writer.valid()){
            ++stats.waits;
            const auto start=Clock::now();
            completions.wait(generation);
            (activeCpu || activePrep ? stats.hostWaitUs : stats.writerWaitUs)+=elapsed(start);
            continue;
        }
        if(std::any_of(window.begin(),window.end(),[](const Node& n){return n.state==cpuPending||n.state==prepPending;}))continue;
        if(!window.empty())throw std::runtime_error("Prepared mixed scheduler made no progress");
    }
    return stats;
}
template<class IsCpu,class Charge,class Cpu,class Prepare,class Gpu,class NeedsGpu,class Sink>
Stats runPrepared(size_t count,unsigned jobs,size_t maxBytes,IsCpu isCpu,Charge charge,
                  Cpu cpu,Prepare prepare,Gpu gpu,NeedsGpu needsGpu,Sink sink){
    using Result=decltype(cpu(size_t(0)));
    return runPreparedWithFallback(count,jobs,maxBytes,isCpu,charge,cpu,prepare,gpu,needsGpu,sink,
        [](size_t,Result)->Result{throw std::runtime_error("Unexpected CPU fallback");},
        [](const Result&){return false;});
}

}
