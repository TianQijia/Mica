#pragma once
#include "../../engine/gpu/common/formats/viewer.hpp"
#include "../../engine/archive/container/progress.hpp"

namespace mica::gsc {
inline void subscribeProgress(ReadOptions& options, bool enabled) {
    if (enabled) shp::progress.enable();
    if (!shp::progress.active()) return;
    options.onProgress=[](const ProgressEvent& event) {
        if (event.activityOnly) return; // keep the six-field CLI stream stable
        shp::progress.present(int(event.percent),size_t(event.completed),size_t(event.total),
                              event.label.c_str(),event.name,
                              !event.determinate || event.state!=TaskState::running,
                              event.kind==TaskKind::encodeBatch || event.kind==TaskKind::decodeBatch);
    };
}
} // namespace mica::gsc
