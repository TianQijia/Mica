// No device or platform SDK is needed: exercise the actual batch planner
// and bounded host pipeline with deterministic byte transforms.
#include "../../src/frontends/cli/gsc_batch.hpp"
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
    b::run(items, read, convert, write);
    assert(writes == 2);

    // Legacy frames have an unbounded expansion relative to their packed
    // size. A conservative oversize budget prevents adjacent prefetch and
    // drains the previous writer before beginning the legacy conversion.
    std::vector<b::Item> mixed{items[0],items[1],items[0]};
    mixed[0].relative="before";mixed[1].relative="legacy";mixed[2].relative="after";
    mixed[1].solitary=true;mixed[1].budget=33;
    const auto groups=b::groups(mixed,32,96);
    assert(groups.size()==3&&groups[1].bytes==33&&groups[1].end-groups[1].begin==1);
    std::atomic<bool> previousWritten{false},legacyConverted{false};
    b::runGrouped(mixed,32,96,[&](const b::Item& item){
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
        b::run(items, [&](const b::Item& item) {
            if (item.size == 2) throw std::runtime_error("read failed");
            return read(item);
        }, convert, write);
    }));
    assert(throws([&] {
        b::run(items, read, convert, [](const b::Item&, const Bytes&) {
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
