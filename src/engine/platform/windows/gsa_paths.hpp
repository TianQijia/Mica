#pragma once
#include "archive_io.hpp"
namespace shfile::native {
using PathKey = std::wstring;
inline PathKey pathKey(const fs::path& path) { return path.native(); }
struct LessPath {
    bool operator()(const std::wstring& a, const std::wstring& b) const {
        const int order = CompareStringOrdinal(a.data(), int(a.size()), b.data(), int(b.size()), TRUE);
        if (!order) throw Error("Cannot compare GSA1 paths");
        return order == CSTR_LESS_THAN;
    }
};
}
