#pragma once
#include "../runtime/backend.hpp"
#include <functional>
#include <optional>

namespace mica::gsc {
struct Cancelled : Error {
    Cancelled() : Error("Mica operation cancelled") {}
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

    void checkpoint() const {
        if (cancelled && cancelled()) throw Cancelled();
    }
    void requireBytes(Wide n) const {
        if (n > maxBytes) throw BudgetError("Mica output exceeds the memory budget");
    }
};

// Owned top-down RGB8/RGBA8 (straight alpha), or a complete original file
// for a platform image decoder. No pointers into codec scratch survive.
struct Preview {
    Bytes data;
    U width = 0, height = 0, channels = 0, stride = 0;
    bool originalVerified = false;
    bool pixels() const { return channels != 0; }
};
} // namespace mica::gsc
