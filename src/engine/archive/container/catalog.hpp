#pragma once
#include "../layers/tiles.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace shp {
struct DirectoryInfo {
    std::uint64_t original,packed;
    std::size_t blocks,entries;
};
struct EntryView {
    std::uint32_t id;
    const std::string& name;
    std::uint64_t size,stored;
    std::uint32_t w,h,depth;
    const std::array<std::uint8_t,32>& hash;
    std::optional<std::uint32_t> alias;
    const std::vector<Tile>& layers;
    std::string kind;
};
struct Details {
    std::string codec;
    std::uint64_t colors=0,alpha=0,repair=0;
    std::uint32_t pngW=0,pngH=0,jxlEffort=0;
};

// Visit entries in index order. Names, hashes and layers borrow storage only
// for the callback, avoiding a second copy of a potentially large directory.
DirectoryInfo visitDirectory(const std::filesystem::path& source,
    const std::function<void(const DirectoryInfo&)>& begin,
    const std::function<void(const EntryView&,const Details&)>& entry);
}
