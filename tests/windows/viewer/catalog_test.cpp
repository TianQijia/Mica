#include "catalog.hpp"
#include <windows.h>
#include <algorithm>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
using namespace mica::gsc;
using mica::win2::Catalog;

size_t id(const Catalog& c, const std::string& path) {
    auto i = std::find_if(c.rows.begin(), c.rows.end(), [&](auto& row) { return row.path == path; });
    check(i != c.rows.end(), "Missing row");
    return size_t(i - c.rows.begin());
}

template<class E = Error, class F> void reject(F fn) {
    try { fn(); } catch (const E&) { return; }
    throw Error("Expected the operation to fail");
}

void navigation(const fs::path& work) {
    const auto source = work / "input";
    fs::create_directories(source / "A/Empty");
    fs::create_directories(source / "A/Sub");
    fs::create_directories(source / "B");
    std::ofstream(source / "A/Sub/target.txt") << "one";
    std::ofstream(source / "A/Sub/zero.bin").close();
    std::ofstream(source / "A/k.JPG") << "opaque";
    std::ofstream(source / fs::u8path("B/记录.txt")) << "note";
    std::ofstream(source / "0.txt") << "z";

    const auto archive = work / "sample.gsa";
    gsa1::pack(archive, {source.u8string()}, 2, false, false, Backend::cpu);
    ReadOptions options;
    options.backend = Backend::metal; // deliberately unavailable on Windows
    Catalog c = Catalog::open(archive, options);
    const auto a = id(c, "A"), b = id(c, "B"), sub = id(c, "A/Sub"), empty = id(c, "A/Empty");
    const auto target = id(c, "A/Sub/target.txt"), k = id(c, "A/k.JPG"), note = id(c, "B/记录.txt");
    check(c.folder == Catalog::root && !c.back() && !c.forward(), "Initial navigation");
    check(c.folders == std::vector<size_t>{a, empty, sub, b}, "Expected preorder folders");
    check(c.visible == std::vector<size_t>{a, b, id(c, "0.txt")}, "Folder order");
    check(c.parent(a) == Catalog::root && c.parent(target) == sub, "Invalid parents");
    check(c.rows[a].size == 9 && c.rows[k].image && !c.rows[note].image, "Size or image hints");
    c.navigate(a);
    c.navigate(sub);
    c.filter(L"TaRgEt");
    check(c.visible == std::vector<size_t>{target}, "Case-insensitive filter");
    c.toggle(target);
    c.filter(L"missing");
    check(c.visible.empty() && c.partial(a) && c.partial(sub) && c.checked(target), "Invisible selection");
    check(c.back() && c.folder == a && c.forward() && c.folder == sub && c.back(), "History");
    c.navigate(b);
    c.navigate(note);
    c.navigate(b);
    check(!c.canForward() && c.folder == b && c.visible.empty(), "History branch or file navigation");
    c.filter(L"记录");
    check(c.visible == std::vector<size_t>{note} && c.rows[note].name == L"记录.txt", "UTF-8 names");
    c.toggle(note);
    c.filter(L"");
    check(c.selectedBytes() == 7 && c.selectedCount() == 2, "Cross-folder selection");
    c.toggle(a);
    check(c.selection() == gsa1::Selection{"A", "B/记录.txt"} && c.selectedCount() == 2 &&
          c.coveredCount() == 7 && c.selectedBytes() == 13 && c.checked(empty) &&
          c.checked(target) && !c.partial(a), "Parent should replace the child");
    c.toggle(target);
    check(c.selection() == gsa1::Selection{"A/Empty", "A/Sub/zero.bin", "A/k.JPG", "B/记录.txt"} &&
          c.coveredCount() == 4 && c.selectedBytes() == 10 && c.partial(a) &&
          !c.checked(target) && c.checked(empty), "Exclude descendant without dropping siblings");
    options.requireSelection = true;
    options.expectedIndex = c.info.indexSha256;
    options.backend = Backend::cpu;
    const auto dest = work / "out";
    gsa1::restoreSelected(archive, dest, c.selection(), options);
    check(fs::is_directory(dest/"A/Empty") && fs::file_size(dest/"A/Sub/zero.bin") == 0 &&
          !fs::exists(dest/"A/Sub/target.txt") && !fs::exists(dest/"0.txt") &&
          fs::file_size(dest/fs::u8path("B/记录.txt")) == 4 && fs::file_size(dest/"A/k.JPG") == 6,
          "Wrong selective restore");
    c.toggle(a);
    c.toggle(a);
    check(c.selection() == gsa1::Selection{"B/记录.txt"} && !c.partial(a), "Independent root");
    c.navigate(Catalog::root);
    c.filter(L"A");
    c.selectVisible(true);
    c.selectVisible(true);
    check(c.selectedIds() == std::vector<size_t>{a, note} && c.selectedBytes() == 13, "Filtered Ctrl+A");
    c.navigate(sub);
    c.filter(L"missing");
    c.selectVisible(false);
    c.selectVisible(true);
    check(c.selectedIds() == std::vector<size_t>{a, note}, "Zero visible rows must preserve selection");
    c.filter(L"target");
    c.selectVisible(false);
    const auto zero = id(c, "A/Sub/zero.bin");
    check(c.selectedIds() == std::vector<size_t>{empty, zero, k, note} && c.selectedBytes() == 10,
          "Excluding a visible descendant must keep hidden siblings and other folders");
    c.navigate(a);
    c.filter(L"Sub");
    c.selectVisible(true);
    check(c.selectedIds() == std::vector<size_t>{empty, sub, k, note} && c.selectedBytes() == 13,
          "Select visible should collapse a partial directory");
    c.filter(L"");
    c.selectVisible(false);
    check(c.selectedIds() == std::vector<size_t>{note}, "Clear visible should preserve another folder");
    c.navigate(Catalog::root);
    c.selectVisible(true);
    check(c.selectedIds() == c.visible && c.coveredCount() == c.rows.size() &&
          c.selectedBytes() == c.info.original, "Full catalog selection");
    c.navigate(a);
    c.selectVisible(false);
    check(!c.partial(a) && !c.checked(a) && c.checked(note) && c.selectedBytes() == 5,
          "Clear all children of a checked parent");
    c.clear();
    check(c.selection().empty() && c.selectedBytes() == 0 && c.coveredCount() == 0, "Clear selection");
    reject([&] { gsa1::readSelected(archive, c.selection(), options); });
    options.expectedIndex->at(0) ^= 1;
    reject([&] { Catalog::open(archive, options); });
    options.cancelled = [] { return true; };
    reject<Cancelled>([&] { Catalog::open(archive, options); });
}

void fixture(const fs::path& root, const fs::path& work) {
    auto archive = root / "legacy.gsa";
    if (!fs::exists(archive)) {
        archive = work / "mixed.gsa";
        gsa1::pack(archive, {(root / "input").u8string()}, 2, false, true, Backend::cpu);
    }
    ReadOptions options;
    options.backend = Backend::metal;
    auto c = Catalog::open(archive, options);
    c.selectVisible(true);
    check(c.selectedCount() == 3 && c.coveredCount() == c.info.entries &&
          c.selectedBytes() == c.info.original, "Full tree coverage");
    c.navigate(id(c, "images"));
    check(c.visible.size() == 5, "Missing fixture images");
    for (auto i : c.visible) check(c.rows[i].image && c.rows[i].stored, "Invalid image row");
    c.filter(L".PNG");
    c.selectVisible(false);
    check(c.visible.size() == 2 && !c.checked(id(c, "images/a.png")) && !c.checked(id(c, "images/b.png")) &&
          c.checked(id(c, "images/rgb.bmp")) && c.checked(id(c, "docs")), "Filtered batch exclusion");
    std::cout << "PASS mixed archive and exact byte totals with unavailable Metal selected\n";
}

int main(int argc, char** argv) {
    try {
        const auto work = fs::current_path() / ("catalog-temp-" + std::to_string(GetCurrentProcessId()));
        check(fs::create_directory(work), "Test directory already exists");
        navigation(work);
        std::cout << "PASS navigation, filtering, bulk selection, extraction, stale snapshot and cancellation\n";
        if (argc == 2) fixture(fs::u8path(argv[1]), work);
        fs::remove_all(work);
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
