// No device or platform SDK is needed: exercise the actual batch planner
// and bounded host pipeline with deterministic byte transforms.
#include "../../src/engine/gpu/common/formats/gsc_batch.hpp"
#include <atomic>
#include <cassert>
#include <fstream>
#include <iostream>
#include <thread>

namespace b = mica::gsc::batch;
namespace fs = std::filesystem;
using Bytes = std::vector<unsigned char>;

int main(int argc, char** argv) {
    assert(argc == 2);
    auto root = fs::u8path(argv[1]);
    fs::create_directories(root / "nested");
    std::ofstream(root / "a.PNG") << 'a';
    std::ofstream(root / "nested" / "b.png") << "bb";
    std::ofstream(root / "other.txt") << "ignore";
    auto valid = [](const fs::path&) {};
    auto items = b::plan(root, true, valid);
    assert(items.size() == 2 && items[0].relative == "a.gsc");
    assert(items[1].relative == fs::path("nested") / "b.gsc");
    auto read = [](const b::Item& item) {
        return Bytes(size_t(item.size), static_cast<unsigned char>(item.size));
    };
    std::atomic<int> writes{0};
    const auto gpuThread = std::this_thread::get_id();
    auto convert = [&](const b::Item&, Bytes& in) {
        assert(std::this_thread::get_id() == gpuThread);
        return Bytes(in.size() + 3, in.front());
    };
    auto write = [&](const b::Item& item, const Bytes& out) {
        assert(out.size() == item.size + 3 && out.front() == item.size);
        ++writes;
    };
    b::run(items, 3, read, convert, write);
    assert(writes == 2);

    // Explicit job limits apply to both pure GPU helpers. Callback thread
    // identities are deterministic; jobs=1 runs everything on the owner,
    // jobs=2 permits only read-ahead, jobs>=3 permits read and write overlap.
    // Compare outputs across budgets without relying on timing/scheduling.
    for(unsigned jobs:{1u,2u,3u,8u}){
        for(bool grouped:{false,true}){
            std::atomic<unsigned> foreignReads{0},foreignWrites{0},conversions{0};
            std::vector<std::pair<fs::path,Bytes>> output;
            auto boundedRead=[&](const b::Item& item){
                if(std::this_thread::get_id()!=gpuThread)++foreignReads;
                return read(item);
            };
            auto boundedConvert=[&](const b::Item& item,Bytes& data){
                ++conversions;return convert(item,data);
            };
            auto boundedWrite=[&](const b::Item& item,const Bytes& data){
                if(std::this_thread::get_id()!=gpuThread)++foreignWrites;
                output.emplace_back(item.relative,data);
            };
            auto independent=items;for(auto& item:independent)item.solitary=true;
            if(grouped)b::runGrouped(independent,8,96,jobs,boundedRead,
                [&](b::Group group,std::vector<Bytes>& data){
                    std::vector<Bytes> result;
                    for(size_t j=group.begin;j<group.end;++j)
                        result.push_back(boundedConvert(items[j],data[j-group.begin]));
                    return result;
                },boundedWrite);
            else b::run(items,jobs,boundedRead,boundedConvert,boundedWrite);
            assert(conversions==2&&output.size()==2);
            for(size_t j=0;j<items.size();++j){
                assert(output[j].first==items[j].relative);
                assert(output[j].second==Bytes(items[j].size+3,static_cast<unsigned char>(items[j].size)));
            }
            assert(foreignReads==(jobs>=2?1u:0u));
            assert(foreignWrites==(jobs>=3?2u:0u));
        }
    }

    // Legacy frames have an unbounded expansion relative to their packed
    // size. A conservative oversize budget prevents adjacent prefetch and
    // drains the previous writer before beginning the legacy conversion.
    std::vector<b::Item> mixed{items[0],items[1],items[0]};
    mixed[0].relative="before";mixed[1].relative="legacy";mixed[2].relative="after";
    mixed[1].solitary=true;mixed[1].budget=33;
    const auto groups=b::groups(mixed,32,96);
    assert(groups.size()==3&&groups[1].bytes==33&&groups[1].end-groups[1].begin==1);
    std::atomic<bool> previousWritten{false},legacyConverted{false};
    b::runGrouped(mixed,32,96,3,[&](const b::Item& item){
        if(item.relative=="after")assert(legacyConverted);
        return read(item);
    },[&](b::Group group,std::vector<Bytes>& data){
        if(mixed[group.begin].relative=="legacy"){
            assert(previousWritten);
            legacyConverted=true;
        }
        return data;
    },[&](const b::Item& item,const Bytes&){
        if(item.relative=="before")previousWritten=true;
    });
    assert(legacyConverted);

    // Both asynchronous failure paths propagate before publication.
    auto throws = [](auto action) {
        try { action(); } catch (const std::runtime_error&) { return true; }
        return false;
    };
    assert(throws([&] {
        b::run(items, 3, [&](const b::Item& item) {
            if (item.size == 2) throw std::runtime_error("read failed");
            return read(item);
        }, convert, write);
    }));
    assert(throws([&] {
        b::run(items, 3, read, convert, [](const b::Item&, const Bytes&) {
            throw std::runtime_error("write failed");
        });
    }));
    fs::create_directories(root / "a.gsc");
    std::ofstream(root / "a.gsc" / "c.png") << 'c';
    assert(throws([&] { b::plan(root, true, valid); }));
    fs::remove_all(root / "a.gsc");
    fs::create_directories(root / "Nested");
    if (!fs::equivalent(root / "Nested", root / "nested")) {
        std::ofstream(root / "Nested" / "c.png") << 'c';
        assert(throws([&] { b::plan(root, true, valid); }));
        fs::remove_all(root / "Nested");
    }
    std::ofstream(root / "a.png") << 'c';
    if (!fs::equivalent(root / "a.PNG", root / "a.png"))
        assert(throws([&] { b::plan(root, true, valid); }));
    fs::remove(root / "a.png");
    std::error_code ec;
    fs::create_symlink(root / "nested", root / "link", ec);
    if (!ec) {
        assert(throws([&] { b::plan(root, true, valid); }));
        fs::remove(root / "link");
    }
    assert(throws([&] { b::plan(root, false, valid); }));
    std::ofstream(root / "nested" / "X.GSC") << "data";
    auto decoded = b::plan(root, false, valid);
    assert(decoded.size() == 1 && decoded[0].relative == fs::path("nested") / "X.png");
    std::cout << "GSC batch host tests passed\n";
}
