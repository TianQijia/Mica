#pragma once
// Host-only batch orchestration shared by CUDA and Metal. GPU work remains
// on the invoking thread, so a single device context and its scratch buffers
// can be reused without cross-thread driver calls.
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <future>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace mica::gsc::batch {
namespace fs = std::filesystem;
struct Item {
    fs::path source, relative;
    uintmax_t size;
};

inline std::string fold(std::string name) {
    for (char& c : name) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return name;
}

template<class Validate>
std::vector<Item> plan(const fs::path& root, bool packing, Validate validate) {
    validate(root);
    if (!fs::is_directory(fs::symlink_status(root)))
        throw std::runtime_error("Batch input must be a real directory");
    std::vector<Item> items;
    std::set<std::string> names;
    std::map<std::string, std::string> directories;
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        validate(entry.path()); // Windows also rejects name-surrogate reparse points
        const auto type = entry.symlink_status();
        if (fs::is_symlink(type))
            throw std::runtime_error("Batch input contains a symbolic link: " + entry.path().u8string());
        if (fs::is_directory(type)) continue;
        if (!fs::is_regular_file(type))
            throw std::runtime_error("Batch input contains a non-regular file: " + entry.path().u8string());
        if (fold(entry.path().extension().u8string()) != (packing ? ".png" : ".gsc")) continue;
        auto relative = entry.path().lexically_relative(root);
        relative.replace_extension(packing ? ".gsc" : ".png");
        if (!names.insert(fold(relative.generic_u8string())).second)
            throw std::runtime_error("Batch output name collision: " + relative.u8string());
        for (auto parent = relative.parent_path(); !parent.empty(); parent = parent.parent_path()) {
            const auto exact = parent.generic_u8string();
            auto [it, inserted] = directories.emplace(fold(exact), exact);
            if (!inserted && it->second != exact)
                throw std::runtime_error("Batch output directory collision: " + exact);
        }
        items.push_back({entry.path(), std::move(relative), entry.file_size()});
    }
    for (const auto& dir : directories)
        if (names.count(dir.first))
            throw std::runtime_error("Batch output file conflicts with directory: " + dir.second);
    if (items.empty()) throw std::runtime_error("No supported images in batch input");
    std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) {
        return a.relative.generic_u8string() < b.relative.generic_u8string();
    });
    return items;
}

// At most one prefetched input and one pending output; oversized buffers
// are processed synchronously instead of multiplying peak host memory.
inline constexpr uintmax_t overlapBytes = 64u << 20;

template<class Read, class Convert, class Write>
void run(const std::vector<Item>& items, Read read, Convert convert, Write write) {
    using Buffer = decltype(read(items.front()));
    std::future<Buffer> next;
    std::future<void> previous;
    for (size_t i = 0; i < items.size(); ++i) {
        auto input = next.valid() ? next.get() : read(items[i]);
        if (input.size() <= overlapBytes && i + 1 < items.size() &&
            items[i+1].size <= overlapBytes) {
            next = std::async(std::launch::async, [&, i] { return read(items[i+1]); });
        }
        if (input.size() > overlapBytes && previous.valid()) previous.get();
        auto output = convert(items[i], input); // only this thread may use the GPU context
        Buffer{}.swap(input); // release input before queueing output
        if (previous.valid()) previous.get();
        if (output.size() <= overlapBytes) {
            previous = std::async(std::launch::async,
                [&, i, data=std::move(output)] { write(items[i], data); });
        } else {
            write(items[i], output);
        }
    }
    if (previous.valid()) previous.get();
}
}
