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
// Fixed-size host worker pool. The admitted packet window, not this queue,
// bounds bytes; tasks are submitted only for a reserved packet.
class HostPool {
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
    explicit HostPool(size_t count){
        try{
            for(size_t i=0;i<count;++i)workers.emplace_back([this]{
                for(;;){
                    std::function<void()> task;
                    {std::unique_lock<std::mutex> lock(mutex);
                    changed.wait(lock,[&]{return stop||!tasks.empty();});
                    if(stop&&tasks.empty())return;
                    task=std::move(tasks.front());tasks.pop();}
                    task();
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
    HostPool pool(workers);
    std::unique_ptr<HostPool> writerPool;
    if(asyncWrite)writerPool=std::make_unique<HostPool>(1);
    std::future<void> writer;
    size_t writingBytes=0,next=0,reserved=0,activeCpu=0,activePrep=0;
    std::deque<Node> window;
    Stats stats;
    while(next<count||!window.empty()||writer.valid()){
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
        for(auto& n:window)if(n.state==prepPending&&!activePrep&&activeCpu+activePrep<workers){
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
                    sink(i,std::move(result));
                });
                ++stats.writerTasks;
            }else{sink(n.index,std::move(*n.result));reserved-=n.bytes;}
            window.pop_front();drained=true;
        }
        if(drained)continue;
        auto it=std::find_if(window.begin(),window.end(),[](const Node& n){return n.state==gpuPending;});
        if(it!=window.end()&&(jobs>1||!(activeCpu+activePrep))){
            ++stats.gpuTasks;if(activeCpu)++stats.gpuWhileCpu;
            if(activePrep)++stats.gpuWhilePrep;
            if(writer.valid())++stats.gpuWhileWriter;
            auto result=gpu(it->index,std::move(it->result));
            it->result.emplace(std::move(result));it->state=needsCpu(*it->result)?cpuPending:ready;continue;
        }
        // No ready device work. A short wait for any host progress avoids
        // blocking indefinitely on an unrelated slow writer/CPU recipe.
        auto waiting=std::find_if(window.begin(),window.end(),[](const Node& n){
            return n.state==cpuRunning||n.state==prepRunning;
        });
        if(waiting!=window.end()){++stats.waits;waiting->future.wait_for(std::chrono::milliseconds(1));continue;}
        if(writer.valid()){++stats.waits;writer.wait_for(std::chrono::milliseconds(1));continue;}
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
