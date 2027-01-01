#pragma once
#include "../runtime/batch_workers.hpp"
#include "../runtime/mixed_prepared.hpp"
// Host-only batch orchestration shared by CUDA and Metal. GPU work remains
// on the invoking thread, so a single device context and its scratch buffers
// can be reused without cross-thread driver calls.
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <future>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace mica::gsc::batch {
namespace fs = std::filesystem;
struct Item {
    fs::path source, relative;
    uintmax_t size;
    uintmax_t budget=0, rows=0;
    bool solitary=false,cpuOnly=false,tiff=false;
};

inline std::string fold(std::string name) {
    for (char& c : name) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return name;
}

template<class Validate,class OutputExtension>
std::vector<Item> plan(const fs::path& root, Validate validate, OutputExtension extension) {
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
        Item item{entry.path(),{},entry.file_size()};
        // A GSC header determines both the output suffix and scheduling
        // metadata. Keep them together when sorting the output plan.
        const auto ext=[&]{
            if constexpr(std::is_invocable_v<OutputExtension,const fs::directory_entry&,Item&>)
                return extension(entry,item);
            else return extension(entry);
        }();
        if(!ext)continue;
        auto relative = entry.path().lexically_relative(root);
        relative.replace_extension(*ext);
        if (!names.insert(fold(relative.generic_u8string())).second)
            throw std::runtime_error("Batch output name collision: " + relative.u8string());
        for (auto parent = relative.parent_path(); !parent.empty(); parent = parent.parent_path()) {
            const auto exact = parent.generic_u8string();
            auto [it, inserted] = directories.emplace(fold(exact), exact);
            if (!inserted && it->second != exact)
                throw std::runtime_error("Batch output directory collision: " + exact);
        }
        item.relative=std::move(relative);
        items.push_back(std::move(item));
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

// Retain the original PNG-only planner for callers explicitly testing the
// legacy batch naming contract.
template<class Validate>
std::vector<Item> plan(const fs::path& root,bool packing,Validate validate){
    return plan(root,validate,[&](const fs::directory_entry& entry)->std::optional<std::string>{
        const auto ext=fold(entry.path().extension().u8string());
        if(ext!=(packing?".png":".gsc"))return std::nullopt;
        return packing?".gsc":".png";
    });
}

// At most one prefetched input and one pending output; oversized buffers
// are processed synchronously instead of multiplying peak host memory.
// jobs counts the invoking device owner: 1 is synchronous, 2 adds reader
// overlap, and >=3 adds an ordered writer (the pure GPU pipeline needs no
// additional host workers).
inline constexpr uintmax_t overlapBytes = 64u << 20;

template<class Read, class Convert, class Write>
void run(const std::vector<Item>& items, unsigned jobs, Read read, Convert convert, Write write) {
    using Buffer = decltype(read(items.front()));
    std::future<Buffer> next;
    std::future<void> previous;
    for (size_t i = 0; i < items.size(); ++i) {
        auto input = next.valid() ? next.get() : read(items[i]);
        if (jobs >= 2 && input.size() <= overlapBytes && i + 1 < items.size() &&
            items[i+1].size <= overlapBytes) {
            next = std::async(std::launch::async, [&, i] { return read(items[i+1]); });
        }
        if (input.size() > overlapBytes && previous.valid()) previous.get();
        auto output = convert(items[i], input); // only this thread may use the GPU context
        Buffer{}.swap(input); // release input before queueing output
        if (previous.valid()) previous.get();
        if (jobs >= 3 && output.size() <= overlapBytes) {
            previous = std::async(std::launch::async,
                [&, i, data=std::move(output)] { write(items[i], data); });
        } else {
            write(items[i], output);
        }
    }
    if (previous.valid()) previous.get();
}
// Group whole files, retaining separate output packets. GPU recipe
// construction/replay sees several images at once, with the same original-
// byte and reconstructed-row limits as GSA. Legacy pixel-only frames run
// individually and large source images never overlap host groups.
struct Group { size_t begin,end; uintmax_t bytes,rows; };
inline std::vector<Group> groups(const std::vector<Item>& items,
                                 uintmax_t maxBytes,uintmax_t maxRows) {
    std::vector<Group> result;
    size_t i=0;
    while(i<items.size()){
        Group g{i,i,0,0};
        while(g.end<items.size()&&g.end-g.begin<512){
            const auto& item=items[g.end];
            uintmax_t n=item.budget?item.budget:item.size;
            if(g.end>g.begin&&(item.solitary||items[g.begin].solitary||
                n>maxBytes-g.bytes||item.rows>maxRows-g.rows))break;
            g.bytes+=n;g.rows+=item.rows;++g.end;
            if(item.solitary||g.bytes>=maxBytes||g.rows>=maxRows)break;
        }
        result.push_back(g);i=g.end;
    }
    return result;
}

template<class Read,class Convert,class Write>
void runGrouped(const std::vector<Item>& items,uintmax_t maxBytes,uintmax_t maxRows,
                unsigned jobs,Read read,Convert convert,Write write,unsigned singleGroupWriters=1){
    using Buffer=decltype(read(items.front()));
    using Buffers=std::vector<Buffer>;
    const auto batches=groups(items,maxBytes,maxRows);
    auto readGroup=[&](Group g){
        Buffers data;data.reserve(g.end-g.begin);
        for(size_t j=g.begin;j<g.end;++j)data.push_back(read(items[j]));
        return data;
    };
    std::future<Buffers> next;
    std::future<void> previous;
    for(size_t i=0;i<batches.size();++i){
        const auto g=batches[i];
        auto input=next.valid()?next.get():readGroup(g);
        if(jobs>=2&&g.bytes<=maxBytes&&i+1<batches.size()&&batches[i+1].bytes<=maxBytes)
            next=std::async(std::launch::async,[&,i]{return readGroup(batches[i+1]);});
        if(g.bytes>maxBytes&&previous.valid())previous.get();
        auto output=convert(g,input);
        Buffers{}.swap(input);
        if(output.size()!=g.end-g.begin)throw std::runtime_error("Invalid GSC batch result count");
        if(previous.valid())previous.get();
        // With one group there is no prefetch or pending writer and the
        // codec workers have joined. Reuse the full job budget in place.
        if(batches.size()==1&&singleGroupWriters>1&&output.size()>1){
            parallel(output.size(),singleGroupWriters,[&](size_t j){write(items[g.begin+j],output[j]);});
            return;
        }
        uintmax_t outputBytes=0;for(const auto& f:output)outputBytes+=f.size();
        auto emit=[&,g](const Buffers& data){
            for(size_t j=g.begin;j<g.end;++j)write(items[j],data[j-g.begin]);
        };
        if(jobs>=3&&outputBytes<=maxBytes)
            previous=std::async(std::launch::async,[emit,data=std::move(output)]{emit(data);});
        else emit(output);
    }
    if(previous.valid())previous.get();
}

// Use the ordered mixed engine only when a CPU-only common source occurs;
// the existing pure GPU prefetch/write pipeline is unchanged.
template<class Read,class CpuConvert,class DeviceConvert,class Write>
mixed::Stats runGroupedMixed(const std::vector<Item>& items,uintmax_t maxBytes,uintmax_t maxRows,
                             unsigned jobs,size_t cap,Read read,CpuConvert cpuConvert,
                             DeviceConvert deviceConvert,Write write){
    using Buffer=decltype(read(items.front()));
    using Buffers=std::vector<Buffer>;
    const auto batches=groups(items,maxBytes,maxRows);
    auto readGroup=[&](size_t i){
        const auto g=batches[i];Buffers data;data.reserve(g.end-g.begin);
        for(size_t j=g.begin;j<g.end;++j)data.push_back(read(items[j]));
        return data;
    };
    auto cpu=[&](size_t i){auto data=readGroup(i);return cpuConvert(batches[i],data);};
    auto prepare=[&](size_t i){return readGroup(i);};
    auto gpu=[&](size_t i,std::optional<Buffers> data){
        if(!data)throw std::runtime_error("GSC GPU packet not prepared");
        return deviceConvert(batches[i],*data);
    };
    return mixed::runPrepared(batches.size(),jobs,cap,
        [&](size_t i){const auto g=batches[i];return g.end==g.begin+1&&items[g.begin].cpuOnly;},
        [&](size_t i){
            const auto g=batches[i];
            const size_t weight=4ull*g.bytes+g.rows+(1u<<20);
            return g.bytes>maxBytes||g.rows>maxRows?std::max(weight,cap+1):weight;
        },cpu,prepare,gpu,[](const Buffers&){return false;},
        [&](size_t i,Buffers data){
            const auto g=batches[i];
            if(data.size()!=g.end-g.begin)throw std::runtime_error("Invalid GSC batch result count");
            for(size_t j=g.begin;j<g.end;++j)write(items[j],data[j-g.begin]);
        });
}

}
