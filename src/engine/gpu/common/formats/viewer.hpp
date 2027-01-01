#pragma once
#include "../runtime/backend.hpp"
#include <functional>
#include <memory>
#include <optional>

namespace mica::gsc {
struct Cancelled : Error {
    Cancelled() : Error("Mica operation cancelled") {}
};

enum class Phase { scanning, reading, encoding, decoding, verifying, writing, publishing };
enum class TaskKind {
    listArchive, encodeArchive, decodeArchive, verifyArchive, readArchive, previewArchive,
    encodeImage, decodeImage, verifyImage, readOriginal, previewImage, encodeBatch, decodeBatch
};
enum class TaskState { running, succeeded, failed, cancelled };
enum class Unit { none, bytes, items };

struct ProgressEvent {
    TaskKind kind{};
    TaskState state = TaskState::running;
    Phase phase = Phase::scanning;
    Unit unit = Unit::none;
    Wide completed = 0, total = 0;
    unsigned percent = 0;
    bool determinate = false, published = false;
    std::string label, name;
};

struct Usage {
    Backend backend = Backend::cpu;
    size_t peakDeviceBytes = 0;
    size_t deviceBudget = 0;
};

// Callbacks belong to one operation. Cancellation may be polled on several
// workers. Progress counts ordered GSA batches.
struct ReadOptions {
    size_t maxBytes = 256u << 20; // total retained payload, separate from codec scratch
    unsigned jobs = 1;
    Backend backend = Backend::automatic;
    std::function<bool()> cancelled;
    std::function<void(size_t completed, size_t total)> progress;
    // Bind a GSA request to a previous visit. Set requireSelection for
    // actions on highlighted rows so a cleared selection cannot expand.
    std::optional<std::array<Byte,32>> expectedIndex;
    bool requireSelection = false;
    // Unknown total means indeterminate. A full phase does not guarantee
    // publication. Only a successful return from the operation does.
    std::function<void(const ProgressEvent&)> onProgress;
    Usage* usage = nullptr; // per-request storage, read only after all work joins

    void checkpoint() const {
        if (cancelled && cancelled()) throw Cancelled();
    }
    void report(Phase phase, Wide completed=0, Wide total=0, unsigned weighted=0,
                const char* label="", const std::string& name={}) const {
        checkpoint();
        if (onProgress) {
            ProgressEvent event;
            event.phase=phase;
            event.completed=completed;
            event.total=total;
            event.percent=weighted;
            event.label=label;
            event.name=name;
            onProgress(event);
            checkpoint();
        }
    }
    void requireBytes(Wide n) const {
        if (n > maxBytes) throw BudgetError("Mica output exceeds the memory budget");
    }
};

class Codec;
// Declare after the owner. Record the high-water mark even on cancellation.
class DeviceUsage {
    Usage* output;
    const Codec* codec;
    const std::unique_ptr<Codec>* owner;
public:
    DeviceUsage(const ReadOptions& options, const Codec& active)
        : output(options.usage), codec(&active), owner(nullptr) {}
    DeviceUsage(const ReadOptions& options, const std::unique_ptr<Codec>& active)
        : output(options.usage), codec(nullptr), owner(&active) {}
    ~DeviceUsage();
};

// Owned top-down RGB8/RGBA8 (straight alpha), or a complete original file
// for a platform image decoder. No pointers into codec scratch survive.
struct Preview {
    Bytes data;
    U width = 0, height = 0, channels = 0, stride = 0;
    bool originalVerified = false;
    bool pixels() const { return channels != 0; }
    void release() noexcept { *this = Preview{}; }
};
} // namespace mica::gsc
