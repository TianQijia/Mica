#pragma once
#include "viewer.hpp"
#include <atomic>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <thread>
#include <windows.h>
#include <objbase.h>

namespace mica::win2 {
// Keep at most one running request, one replacement and one pending result.
// Window code consumes updates on a timer, never queues one Windows message
// per file. Only the worker owns the WIC and codec objects for a job.
class Worker {
public:
    using Apply = std::function<void()>;
    using Work = std::function<Apply(const gsc::ReadOptions&)>;
    struct Update {
        uint64_t ticket = 0;
        std::optional<gsc::ProgressEvent> progress;
        std::exception_ptr error;
        Apply apply;
        gsc::Usage usage{};
        bool finished = false;
    };
private:
    struct Job {
        uint64_t ticket;
        gsc::ReadOptions options;
        Work execute;
    };
    std::atomic<uint64_t> generation{0}, cancelled{0};
    std::mutex gate;
    std::condition_variable wake;
    std::optional<Job> next;
    Update latest;
    bool stopping = false, running = false;
    std::thread thread;

    void run() {
        const auto hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        for (;;) {
            std::unique_lock<std::mutex> lock(gate);
            wake.wait(lock,[&]{return stopping || next.has_value();});
            if (stopping) break;
            auto job=std::move(*next);
            next.reset();
            running=true;
            lock.unlock();
            Update result;
            result.ticket=job.ticket;
            result.finished=true;
            try {
                if (FAILED(hr)) throw gsc::Error("Cannot initialize the image worker");
                job.options.usage=&result.usage;
                job.options.cancelled=[&,id=job.ticket] {
                    return generation.load()!=id || cancelled.load()==id;
                };
                job.options.onProgress=[&,id=job.ticket](const gsc::ProgressEvent& event) {
                    if (event.state!=gsc::TaskState::running) {
                        result.progress=event;
                        return;
                    }
                    std::lock_guard<std::mutex> guard(gate);
                    if (generation.load()==id) latest.progress=event;
                };
                result.apply=job.execute(job.options);
            } catch (...) {
                result.error=std::current_exception();
            }
            lock.lock();
            if (!stopping && generation.load()==job.ticket) latest=std::move(result);
            running=false;
            lock.unlock();
        }
        if (SUCCEEDED(hr)) CoUninitialize();
    }
public:
    Worker(): thread([this]{run();}) {}
    Worker(const Worker&)=delete;
    Worker& operator=(const Worker&)=delete;
    ~Worker() {
        {
            std::lock_guard<std::mutex> lock(gate);
            ++generation;
            stopping=true;
            next.reset();
            latest={};
        }
        wake.notify_one();
        thread.join();
    }
    uint64_t submit(gsc::ReadOptions options, Work work) {
        std::lock_guard<std::mutex> lock(gate);
        auto id=++generation;
        next=Job{id,std::move(options),std::move(work)};
        latest={};
        latest.ticket=id;
        wake.notify_one();
        return id;
    }
    // A save can win the race against a cancel. Keep its real final state.
    void cancel() { cancelled=generation.load(); }
    void discard() {
        std::lock_guard<std::mutex> lock(gate);
        ++generation;
        next.reset();
        latest={};
    }
    bool idle() {
        std::lock_guard<std::mutex> lock(gate);
        return !running && !next;
    }
    Update poll() {
        std::lock_guard<std::mutex> lock(gate);
        Update result=std::move(latest);
        latest={};
        latest.ticket=generation.load();
        return result;
    }
};
} // namespace mica::win2
