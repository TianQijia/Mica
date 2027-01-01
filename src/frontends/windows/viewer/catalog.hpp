#pragma once
#include "gsa1.hpp"
#include <set>

namespace mica::win2 {
struct Row {
    std::string path; // exact UTF-8 selector in this snapshot
    std::wstring name;
    bool directory;
    uint64_t size, stored; // subtree totals for directories
    std::wstring kind;
    bool image;
};

class Catalog {
public:
    static constexpr size_t root = SIZE_MAX;
    gsc::gsa1::Summary info{};
    std::vector<Row> rows; // archive IDs remain stable when the view changes
    size_t folder = root;
    std::vector<size_t> visible, folders;

    static Catalog open(const std::filesystem::path&, const gsc::ReadOptions& = {});
    size_t parent(size_t id) const;
    void navigate(size_t folderId);
    bool back();
    bool forward();
    bool canBack() const { return position_ != 0; }
    bool canForward() const { return position_ + 1 < history_.size(); }
    void filter(std::wstring text);

    void toggle(size_t id);
    void selectVisible(bool selected);
    void clear();
    bool checked(size_t id) const;
    bool partial(size_t id) const;
    size_t selectedCount() const { return marks_.size(); } // distinct extraction roots
    size_t coveredCount() const { return covered_; } // includes descendants
    uint64_t selectedBytes() const { return bytes_; }
    std::vector<size_t> selectedIds() const;
    // For checked-only actions set requireSelection and expectedIndex=info.indexSha256.
    // Passing an empty selection to the engine otherwise means the entire archive.
    gsc::gsa1::Selection selection() const;

private:
    struct Node {
        size_t parent = root, first = 0, count = 1;
        std::vector<size_t> children;
    };
    std::vector<Node> nodes_;
    std::vector<size_t> top_, order_, history_{root};
    size_t position_ = 0, covered_ = 0;
    std::wstring query_;
    using Marks = std::set<size_t>;
    Marks marks_; // disjoint subtree starts in preorder, independent of visible
    uint64_t bytes_ = 0;
    size_t covering(size_t id) const;
    void setSiblings(const std::vector<size_t>& ids, bool selected);
    void mark(size_t id, Marks::iterator hint);
    Marks::iterator unmark(Marks::iterator it);
    void refresh();
};
} // namespace mica::win2
