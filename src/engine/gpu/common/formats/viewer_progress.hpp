#pragma once
#include "viewer.hpp"
#include <chrono>
#include <cstdio>
#include <mutex>

namespace mica::gsc {
namespace detail {
// Serialize only the operation's snapshots and callbacks, never the work.
class TaskProgress {
    const ReadOptions& client;
    const TaskKind kind;
    ProgressEvent last;
    std::mutex gate;
    LaneProgress cpu{Backend::cpu}, gpu{};
    static constexpr size_t phases=size_t(Phase::publishing)+1;
    Wide counts[2][phases]{}, verified[2]{}, overlap=0;
    using Clock=std::chrono::steady_clock;
    Clock::time_point verifyStart{}, started=Clock::now();
    Clock::duration verifyDuration{};
    Clock::time_point readbackStart{};
    Clock::duration readbackDuration{};
    Usage metrics{};
    Wide verifying=0;
    bool trace=false;

    void send(bool activity) {
        if (!client.onProgress) return;
        last.cpu=cpu;
        last.gpu=gpu;
        last.activityOnly=activity;
        client.onProgress(last);
    }

    const char* stage(Phase p) const {
        switch (p) {
            case Phase::scanning: return kind==TaskKind::encodeArchive?"扫描目录":"读取目录或文件头";
            case Phase::reading: return "读取数据";
            case Phase::encoding: return "编码";
            case Phase::decoding: return "解码";
            case Phase::verifying: return "校验";
            case Phase::writing: return "写入文件";
            case Phase::publishing: return "保存文件";
        }
        return "";
    }
    const char* success() const {
        switch (kind) {
            case TaskKind::encodeArchive: return "打包并校验完成";
            case TaskKind::decodeArchive: return "解压完成";
            case TaskKind::verifyArchive:
            case TaskKind::verifyImage: return "校验通过";
            case TaskKind::previewImage:
            case TaskKind::previewArchive: return "预览数据已就绪";
            case TaskKind::encodeImage:
            case TaskKind::encodeBatch: return "编码完成";
            case TaskKind::decodeImage:
            case TaskKind::decodeBatch: return "导出完成";
            default: return "读取完成";
        }
    }
    // Map actual phase counters into the operation's progress range. No
    // elapsed-time interpolation. Unknown work holds the last lower bound.
    unsigned percent(const ProgressEvent& e) const {
        if (e.phase==Phase::publishing) return 99;
        if (!e.total) return last.percent;
        const auto scaled=[&](unsigned start,unsigned end) {
            return start+unsigned((end-start)*e.completed/e.total);
        };
        if (kind==TaskKind::encodeArchive) {
            // Preserve the CLI's weighted 0..65 write and 65..99 readback.
            return e.phase==Phase::verifying ? 65+34*e.percent/100 : 65*e.percent/100;
        }
        if (kind==TaskKind::decodeArchive || kind==TaskKind::verifyArchive ||
            kind==TaskKind::readArchive || kind==TaskKind::previewArchive)
            return e.percent; // weighted file progress
        if (kind==TaskKind::encodeBatch && e.percent) return e.percent;
        if (kind==TaskKind::encodeBatch || kind==TaskKind::decodeBatch ||
            kind==TaskKind::listArchive) return scaled(0,99);
        if (e.phase==Phase::reading) return scaled(0,20);
        if (e.phase==Phase::writing) return scaled(80,99);
        const bool disk=kind==TaskKind::encodeImage || kind==TaskKind::decodeImage;
        return scaled(20,disk?80:99);
    }

public:
    TaskProgress(TaskKind k, const ReadOptions& options):client(options),kind(k) {
        last.kind=k;
        const auto* flag=std::getenv("MICA_VERIFY_STATS");
        trace=flag && flag[0]=='1' && !flag[1];
    }
    bool observe() const { return trace || bool(client.onProgress); }
    Usage* counters() { return client.usage ? client.usage : trace ? &metrics : nullptr; }
    void work(Backend backend, Phase phase, Wide bytes, Activity state) {
        std::lock_guard<std::mutex> lock(gate);
        check(backend!=Backend::automatic,"Missing work backend");
        const size_t side=backend==Backend::cpu?0:1;
        auto& lane=side?gpu:cpu;
        auto& group=counts[side][size_t(phase)];
        lane.backend=backend;
        lane.phase=phase;
        if (state==Activity::begin) {
            ++lane.total;
            ++lane.active;
            ++group;
            if (cpu.active && gpu.active) ++overlap;
            if (phase==Phase::verifying && !verifying++) verifyStart=Clock::now();
        } else {
            check(group && lane.active,"Unbalanced work progress");
            --group;
            --lane.active;
            if (phase==Phase::verifying && !--verifying) verifyDuration+=Clock::now()-verifyStart;
            if (state==Activity::succeeded) {
                ++lane.completed;
                lane.bytes+=bytes;
                if (phase==Phase::verifying) verified[side]+=bytes;
            }
            if (!group && lane.active) {
                for (size_t i=0;i<phases;++i)
                    if (counts[side][i]) { lane.phase=Phase(i); break; }
            }
        }
        send(true);
    }
    void update(ProgressEvent event) {
        std::lock_guard<std::mutex> lock(gate);
        check(event.completed<=event.total,"Invalid progress counters");
        if (trace && kind==TaskKind::encodeArchive) {
            if (event.phase==Phase::reading) readbackStart=Clock::now();
            if (event.phase==Phase::publishing && readbackStart!=Clock::time_point{})
                readbackDuration=Clock::now()-readbackStart;
        }
        event.kind=kind;
        if (event.label.empty()) event.label=stage(event.phase);
        if (event.total) {
            event.determinate=true;
            const bool bytes=event.phase==Phase::writing ||
                (event.phase==Phase::reading && kind!=TaskKind::listArchive);
            event.unit=bytes?Unit::bytes:Unit::items;
        }
        event.percent=std::max(last.percent,std::min(99u,percent(event)));
        if (event.phase==Phase::publishing) {
            event.completed=last.completed;
            event.total=last.total;
            event.unit=last.unit;
        }
        last=std::move(event);
        send(false);
    }
    void finish(TaskState state) noexcept {
        if (trace) {
            using Micros=std::chrono::microseconds;
            const auto& usage=*counters();
            std::fprintf(stderr,"MICA_VERIFY_STATS wall_us=%lld verify_us=%lld readback_us=%lld "
                "cpu_tasks=%llu gpu_tasks=%llu cpu_verify_bytes=%llu gpu_verify_bytes=%llu overlap_starts=%llu "
                "sha_gpu_batches=%llu sha_gpu_messages=%llu sha_gpu_bytes=%llu sha_resident_bytes=%llu device_peak=%llu\n",
                (long long)std::chrono::duration_cast<Micros>(Clock::now()-started).count(),
                (long long)std::chrono::duration_cast<Micros>(verifyDuration).count(),
                (long long)std::chrono::duration_cast<Micros>(readbackDuration).count(),
                (unsigned long long)cpu.completed,(unsigned long long)gpu.completed,
                (unsigned long long)verified[0],(unsigned long long)verified[1],(unsigned long long)overlap,
                (unsigned long long)usage.gpuDigestBatches,(unsigned long long)usage.gpuDigestMessages,
                (unsigned long long)usage.gpuDigestBytes,(unsigned long long)usage.residentDigestBytes,
                (unsigned long long)usage.peakDeviceBytes);
        }
        if (!client.onProgress) return;
        // A terminal notification cannot undo a commit or replace an
        // operation's original exception if a UI observer has closed.
        try {
            last.state=state;
            if (state==TaskState::succeeded) {
                last.percent=100;
                last.determinate=true;
                last.published=last.phase==Phase::publishing;
                last.label=success();
            } else last.label=state==TaskState::cancelled?"已取消":"失败";
            cpu.active=gpu.active=0;
            send(false);
        } catch (...) {}
    }
};
} // namespace detail

template<class Fn>
auto runTask(TaskKind kind, const ReadOptions& options, Fn operation) {
    detail::TaskProgress progress(kind,options);
    ReadOptions task=options;
    task.usage=progress.counters();
    if (progress.observe()) task.activity=[&](Backend b, Phase p, Wide n, Activity a) {
        progress.work(b,p,n,a);
    };
    if (progress.observe()) task.onProgress=[&](const ProgressEvent& e){progress.update(e);};
    try {
        if (const auto* policy=std::getenv("MICA_VERIFY_BACKEND"); policy && *policy) {
            if (std::strcmp(policy,"cpu")==0) task.digests=DigestPolicy::cpu;
            else if (std::strcmp(policy,"gpu")==0) task.digests=DigestPolicy::gpu;
            else check(std::strcmp(policy,"auto")==0,"Expected MICA_VERIFY_BACKEND=auto, cpu or gpu");
        }
        auto result=operation(task);
        progress.finish(TaskState::succeeded);
        return result;
    } catch (const Cancelled&) {
        progress.finish(TaskState::cancelled);
        throw;
    } catch (...) {
        progress.finish(TaskState::failed);
        throw;
    }
}
} // namespace mica::gsc
