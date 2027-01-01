#pragma once
#include "viewer.hpp"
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
    std::array<Byte,32> indexSha256{};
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
Summary visit(const std::filesystem::path& path,
              const std::function<void(const Summary&)>& begin,
              const std::function<void(std::size_t,const Member&)>& entry,
              const ReadOptions& options);
Summary pack(const std::filesystem::path& output,
             const std::vector<std::string>& sources, unsigned jobs, bool fast,bool cpuJpeg=false,
             Backend request=environmentBackend());
Summary pack(const std::filesystem::path& output, const std::vector<std::string>& sources,
             const ReadOptions& options, bool fast=false, bool cpuJpeg=false);
// An empty destination verifies without creating files.
Summary restore(const std::filesystem::path& path, const std::filesystem::path& destination,
                const std::string& selection, unsigned jobs, Backend request=environmentBackend());

using Selection = std::vector<std::string>;
// Empty selection means all. Individual selectors must be nonempty,
// exact UTF-8 archive paths. Directories include all their descendants.
// An empty destination verifies the selection without writing files.
Summary restoreSelected(const std::filesystem::path& path, const std::filesystem::path& destination,
                        const Selection& selection, unsigned jobs, Backend request=environmentBackend());
Summary restoreSelected(const std::filesystem::path& path, const std::filesystem::path& destination,
                        const Selection& selection, const ReadOptions& options = {});

struct MemoryEntry {
    std::string name;
    U mode;
    bool directory;
    Bytes data;
};
struct PreviewEntry {
    std::string name;
    Preview image;
};

// Results are unique and in index order. readSelected includes selected
// directories. previewSelected returns files only. Single-file calls
// reject directories. All original bytes are checked against member SHA-256.
Bytes readFile(const std::filesystem::path& path, const std::string& name,
               const ReadOptions& options = {});
std::vector<MemoryEntry> readSelected(const std::filesystem::path& path,
                                      const Selection& selection, const ReadOptions& options = {});
Preview preview(const std::filesystem::path& path, const std::string& name,
                const ReadOptions& options = {});
std::vector<PreviewEntry> previewSelected(const std::filesystem::path& path,
                                         const Selection& selection, const ReadOptions& options = {});
} // namespace mica::gsc::gsa1
