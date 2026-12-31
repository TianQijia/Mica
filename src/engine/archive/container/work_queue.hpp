#pragma once
#include "index.hpp"
#include <algorithm>
#include <condition_variable>
#include <deque>
#include <exception>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>

namespace shp {
// The main thread owns the index and cache; independent file workers use
// only immutable entries, a separately synchronized archive reader and
// their own codec scratch space. Reservations live until the output is
// verified and written, not just until pixels have been decoded.
class ParallelWork {
    struct Job {u64 bytes;std::function<void()> fn;};
    std::mutex gate;
    std::condition_variable changed;
    std::deque<Job> pending;
    vector<std::thread> workers;
    std::exception_ptr error;
    u64 outstanding=0;
    unsigned active=0;
    bool stopping=false;
    void run(){
        for(;;){
            Job job{};
            {
                std::unique_lock<std::mutex> lock(gate);
                changed.wait(lock,[&]{return stopping||!pending.empty();});
                if(pending.empty())return;
                job=std::move(pending.front());pending.pop_front();
            }
            std::exception_ptr failure;
            try{job.fn();}catch(...){failure=std::current_exception();}
            // Release all captured buffers before waking the submitter.
            job.fn=nullptr;
            {
                std::lock_guard<std::mutex> lock(gate);
                if(failure&&!error)error=failure;
                outstanding-=job.bytes;--active;
            }
            changed.notify_all();
        }
    }
    void stop() noexcept {
        {std::lock_guard<std::mutex> lock(gate);stopping=true;}
        changed.notify_all();
        for(auto& worker:workers)if(worker.joinable())worker.join();
    }
public:
    explicit ParallelWork(unsigned count){
        workers.reserve(count);
        try{for(unsigned i=0;i<count;++i)workers.emplace_back([this]{run();});}
        catch(...){stop();throw;}
    }
    ParallelWork(const ParallelWork&)=delete;
    ParallelWork& operator=(const ParallelWork&)=delete;
    ~ParallelWork(){stop();}
    void submit(u64 bytes,u64 budget,unsigned limit,std::function<void()> fn){
        if(bytes>budget)throw std::runtime_error("并行任务超出可用内存预算");
        std::unique_lock<std::mutex> lock(gate);
        changed.wait(lock,[&]{return error||(active<limit&&outstanding<=budget-bytes);});
        if(error)std::rethrow_exception(error);
        pending.push_back({bytes,std::move(fn)});outstanding+=bytes;++active;
        lock.unlock();changed.notify_all();
    }
    void wait(){
        std::unique_lock<std::mutex> lock(gate);
        changed.wait(lock,[&]{return !active;});
        if(error)std::rethrow_exception(error);
    }
};
// File-level workers should not each create eight additional codec threads.
// For the neural codecs this parameter is part of the fixed lane contract,
// not a flexible thread budget: PYF1 requires eight, PYM1/CXM require one.
extern thread_local unsigned codecThreadCap;
inline unsigned perFileThreads(unsigned jobs){
    return std::clamp(std::thread::hardware_concurrency()/jobs,1u,8u);
}
}
