#pragma once
#include "../runtime/backend.hpp"
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace mica::gsc::gsa1 {
struct Summary {
    std::size_t entries, blocks;
    std::uint64_t original, packed;
    std::size_t peak = 0, budget = 0;
    Backend images = Backend::automatic;
};

// Strings and hashes are borrowed only for the duration of the callback.
struct Member {
    const std::string& name;
    const std::array<std::uint8_t,32>& hash;
    std::uint64_t size, stored;
    std::uint32_t mode;
    bool directory, png, originalPng, bmp, originalBmp, jpeg,tiff,cpuCompressed,cpuStored,legacyBytes;
};
Summary visit(const std::filesystem::path& path,
              const std::function<void(const Summary&)>& begin,
              const std::function<void(std::size_t,const Member&)>& entry);
Summary pack(const std::filesystem::path& output,
             const std::vector<std::string>& sources, unsigned jobs, bool fast,bool cpuJpeg=false,
             Backend request=environmentBackend());
// An empty destination verifies without creating files.
Summary restore(const std::filesystem::path& path, const std::filesystem::path& destination,
                const std::string& selection, unsigned jobs, Backend request=environmentBackend());
}
