#pragma once
#include "viewer.hpp"

namespace mica::gsc {
namespace detail {
// The callback is synchronous. A job's ordered sink (or its locked file
// accounting) serializes updates. No state is shared between requests.
class TaskProgress {
    const ReadOptions& client;
    const TaskKind kind;
    ProgressEvent last;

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
    }
    void update(ProgressEvent event) {
        check(event.completed<=event.total,"Invalid progress counters");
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
        client.onProgress(last);
    }
    void finish(TaskState state) noexcept {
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
            client.onProgress(last);
        } catch (...) {}
    }
};
} // namespace detail

template<class Fn>
auto runTask(TaskKind kind, const ReadOptions& options, Fn operation) {
    detail::TaskProgress progress(kind,options);
    ReadOptions task=options;
    if (options.onProgress) task.onProgress=[&](const ProgressEvent& e){progress.update(e);};
    try {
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
