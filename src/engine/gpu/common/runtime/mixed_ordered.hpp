#pragma once
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <deque>
#include <cstdlib>
#include <iostream>
#include <future>
#include <optional>
#include <stdexcept>
#include <utility>

// Bounded lookahead for CPU-only work and one device owner. CPU callbacks
// never run on the caller/device thread; GPU callbacks never run on workers.
// The sink is strictly ordered even when the device processes later ready
// items while an earlier CPU task is still running. All exceptions propagate.
namespace mica::gsc::mixed {
struct Stats {
    size_t peakBytes=0,peakItems=0,peakCpu=0,cpuTasks=0,gpuTasks=0,gpuWhileCpu=0,waits=0;
    size_t prepTasks=0,writerTasks=0,peakWorkers=0,gpuWhilePrep=0,gpuWhileWriter=0;
    size_t ownerUs=0,ownerMaxUs=0,hostWaitUs=0,writerWaitUs=0,writerUs=0;
};
inline void report(const char* label,Stats s,bool cpuCodec=false,unsigned outerJobs=0,unsigned codecJobs=1){
    const auto flag=std::getenv("MICA_MIXED_STATS");
    if(!flag || *flag!='1')return;
    // The ordered owner executes image tasks on the selected backend.
    // CPU image tasks must not count as GPU work or device overlap.
    if(cpuCodec){
        s.cpuTasks+=s.gpuTasks;
        s.gpuTasks=s.gpuWhileCpu=s.gpuWhilePrep=s.gpuWhileWriter=0;
    }
    std::cerr<<"MICA_MIXED_STATS "<<label<<" cpu="<<s.cpuTasks<<" gpu="<<s.gpuTasks
                 <<" gpu_while_cpu_pending="<<s.gpuWhileCpu<<" peak_cpu="<<s.peakCpu
                 <<" peak_reserved_bytes="<<s.peakBytes<<" peak_items="<<s.peakItems
                 <<" prep="<<s.prepTasks<<" writer="<<s.writerTasks<<" peak_workers="<<s.peakWorkers
                 <<" gpu_while_prep_pending="<<s.gpuWhilePrep<<" gpu_while_writer_pending="<<s.gpuWhileWriter
                 <<" waits="<<s.waits<<" owner_us="<<s.ownerUs<<" max_owner_us="<<s.ownerMaxUs
                 <<" host_wait_us="<<s.hostWaitUs<<" writer_wait_us="<<s.writerWaitUs
                 <<" writer_us="<<s.writerUs;
    if(outerJobs) std::cerr<<" pipeline_jobs="<<outerJobs<<" codec_jobs="<<codecJobs
                           <<" job_budget="<<(outerJobs+codecJobs-1);
    std::cerr<<'\n';
}
inline size_t budget(size_t hostBudget){
    return std::max(size_t(1),std::min(size_t(256u<<20),hostBudget/4));
}
template<class IsCpu,class Charge,class Cpu,class Gpu,class NeedsGpu,class Sink>
Stats run(size_t count,unsigned jobs,size_t maxBytes,IsCpu isCpu,Charge charge,
          Cpu cpu,Gpu gpu,NeedsGpu needsGpu,Sink sink){
    using Result=decltype(cpu(size_t(0)));
    enum State { cpuPending,cpuRunning,gpuPending,ready };
    struct Node {
        size_t index,bytes;
        State state;
        std::future<Result> future;
        std::optional<Result> result;
        Node(size_t i,size_t n,State s):index(i),bytes(n),state(s){}
    };
    if(!jobs||!maxBytes)throw std::runtime_error("Invalid mixed scheduling limits");
    const size_t cpuLimit=jobs>1?jobs-1:1;
    const size_t itemLimit=jobs>1?size_t(jobs)+1:1;
    std::deque<Node> window;
    size_t next=0,reserved=0,active=0;
    Stats stats;
    while(next<count||!window.empty()){
        while(next<count&&window.size()<itemLimit){
            const size_t bytes=std::max(size_t(1),size_t(charge(next)));
            // An individually oversized packet is allowed alone, never
            // overlapping another CPU or device packet.
            if(!window.empty()&&(reserved>maxBytes||bytes>maxBytes-reserved))break;
            window.emplace_back(next,bytes,isCpu(next)?cpuPending:gpuPending);
            reserved+=bytes;++next;
            stats.peakBytes=std::max(stats.peakBytes,reserved);
            stats.peakItems=std::max(stats.peakItems,window.size());
        }
        for(auto& n:window)if(n.state==cpuPending&&active<cpuLimit){
            n.future=std::async(std::launch::async,cpu,n.index);n.state=cpuRunning;
            ++active;++stats.cpuTasks;stats.peakCpu=std::max(stats.peakCpu,active);
        }
        for(auto& n:window)if(n.state==cpuRunning&&
            n.future.wait_for(std::chrono::seconds(0))==std::future_status::ready){
            n.result.emplace(n.future.get());--active;
            n.state=needsGpu(*n.result)?gpuPending:ready;
        }
        bool drained=false;
        while(!window.empty()&&window.front().state==ready){
            auto& n=window.front();sink(n.index,std::move(*n.result));reserved-=n.bytes;
            window.pop_front();drained=true;
        }
        if(drained)continue;
        // Preserve device task order but do not wait on a preceding CPU
        // recipe if another admitted device packet is ready.
        auto it=std::find_if(window.begin(),window.end(),[](const Node& n){return n.state==gpuPending;});
        if(it!=window.end()&&(jobs>1||!active)){
            ++stats.gpuTasks;if(active)++stats.gpuWhileCpu;
            auto result=gpu(it->index,std::move(it->result));it->result.emplace(std::move(result));it->state=ready;
            continue;
        }
        auto waiting=std::find_if(window.begin(),window.end(),[](const Node& n){return n.state==cpuRunning;});
        if(waiting!=window.end()){++stats.waits;waiting->future.wait();continue;}
        // A ready CPU result may have freed a worker slot above; admit the
        // remaining CPU work on the next iteration even if sink is blocked.
        if(std::any_of(window.begin(),window.end(),[](const Node& n){return n.state==cpuPending;}))continue;
        if(!window.empty())throw std::runtime_error("Mixed scheduler made no progress");
    }
    return stats;
}
}
