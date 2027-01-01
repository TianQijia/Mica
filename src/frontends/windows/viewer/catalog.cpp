#include "catalog.hpp"
#include "image_source_types.hpp"
#include <windows.h>
#include <algorithm>
#include <string_view>
#include <unordered_map>

namespace mica::win2 {
namespace {
namespace fs = std::filesystem;

Row describe(const gsc::gsa1::Member& member) {
    const auto name = fs::u8path(member.name).filename();
    Row row{member.name, name.wstring(), member.directory, member.size, member.stored, L"文件夹", false};
    if (row.directory) return row;
    auto ext = name.extension().u8string();
    for (auto& c : ext) if ('A' <= c && c <= 'Z') c += 'a' - 'A';
    // Ordinary stored images carry no codec hint. An extension only enables
    // a preview attempt; success is determined by the in-memory decoder.
    if (member.png || ext == ".png") row.kind = L"PNG";
    else if (member.bmp || ext == ".bmp") row.kind = L"BMP";
    else if (member.jpeg || gsc::image_source::matchesExtension(gsc::image_source::jpeg, ext)) row.kind = L"JPEG";
    else if (member.tiff || gsc::image_source::matchesExtension(gsc::image_source::tiff, ext)) row.kind = L"TIFF";
    else {
        row.kind = L"文件";
        if (ext.size() > 1 && ext.size() <= 12) {
            row.kind = name.extension().wstring().substr(1);
            for (auto& c : row.kind) if (L'a' <= c && c <= L'z') c -= L'a' - L'A';
        }
        row.image = gsc::image_source::supportedExtension(ext);
        return row;
    }
    row.image = true;
    return row;
}
} // namespace

Catalog Catalog::open(const fs::path& path, const gsc::ReadOptions& opts) {
    Catalog c;
    // visit guarantees parents before children. Build the adjacency lists
    // while copying borrowed member names. Reserve once to keep views stable.
    std::unordered_map<std::string_view, size_t> dirs;
    c.info = gsc::gsa1::visit(path, [&](const auto& info) {
        c.rows.reserve(info.entries);
        c.nodes_.resize(info.entries);
    }, [&](size_t id, const auto& member) {
        c.rows.push_back(describe(member));
        std::string_view key = c.rows.back().path;
        if (member.directory) dirs.emplace(key, id);
        auto slash = key.rfind('/');
        auto& parent = c.nodes_[id].parent;
        if (slash != key.npos) parent = dirs.at(key.substr(0, slash));
        (parent == root ? c.top_ : c.nodes_[parent].children).push_back(id);
    }, opts);
    auto sortChildren = [&](auto& children) {
        std::sort(children.begin(), children.end(), [&](size_t a, size_t b) {
            const auto& x = c.rows[a];
            const auto& y = c.rows[b];
            if (x.directory != y.directory) return x.directory;
            return CompareStringOrdinal(x.name.c_str(), -1, y.name.c_str(), -1, TRUE) == CSTR_LESS_THAN;
        });
    };
    for (size_t i = c.rows.size(); i-- > 0;) {
        opts.checkpoint();
        auto& n = c.nodes_[i];
        if (!n.children.empty()) sortChildren(n.children);
        if (n.parent == root) continue;
        c.nodes_[n.parent].count += n.count;
        c.rows[n.parent].size += c.rows[i].size;
        c.rows[n.parent].stored += c.rows[i].stored;
    }
    sortChildren(c.top_);
    c.order_.reserve(c.rows.size());
    std::vector<size_t> pending(c.top_.rbegin(), c.top_.rend());
    while (!pending.empty()) {
        opts.checkpoint();
        const auto id = pending.back();
        pending.pop_back();
        auto& n = c.nodes_[id];
        n.first = c.order_.size();
        c.order_.push_back(id);
        if (c.rows[id].directory) c.folders.push_back(id);
        pending.insert(pending.end(), n.children.rbegin(), n.children.rend());
    }
    c.refresh();
    return c;
}

size_t Catalog::parent(size_t id) const {
    return id < nodes_.size() ? nodes_[id].parent : root;
}

void Catalog::refresh() {
    folder = history_[position_];
    const auto& children = folder == root ? top_ : nodes_[folder].children;
    visible.clear();
    for (auto id : children) {
        const auto& name = rows[id].name;
        if (query_.empty() || (query_.size() <= name.size() &&
            FindStringOrdinal(FIND_FROMSTART, name.c_str(), int(name.size()), query_.c_str(),
                              int(query_.size()), TRUE) >= 0))
            visible.push_back(id);
    }
}

void Catalog::filter(std::wstring text) {
    query_ = std::move(text);
    refresh();
}

void Catalog::navigate(size_t id) {
    if (id == folder || (id != root && (id >= rows.size() || !rows[id].directory))) return;
    history_.resize(position_ + 1);
    history_.push_back(id);
    ++position_;
    refresh();
}

bool Catalog::back() {
    if (!canBack()) return false;
    --position_;
    refresh();
    return true;
}

bool Catalog::forward() {
    if (!canForward()) return false;
    ++position_;
    refresh();
    return true;
}

size_t Catalog::covering(size_t id) const {
    if (id >= nodes_.size()) return root;
    const auto start = nodes_[id].first;
    auto it = marks_.upper_bound(start);
    if (it == marks_.begin()) return root;
    const auto anchor = order_[*--it];
    return start < *it + nodes_[anchor].count ? anchor : root;
}

bool Catalog::checked(size_t id) const { return covering(id) != root; }

bool Catalog::partial(size_t id) const {
    if (id >= nodes_.size()) return false;
    const auto& n = nodes_[id];
    const auto it = marks_.upper_bound(n.first);
    return it != marks_.end() && *it < n.first + n.count;
}

void Catalog::mark(size_t id, Marks::iterator hint) {
    marks_.insert(hint, nodes_[id].first);
    bytes_ += rows[id].size;
    covered_ += nodes_[id].count;
}

Catalog::Marks::iterator Catalog::unmark(Marks::iterator it) {
    const auto id = order_[*it];
    bytes_ -= rows[id].size;
    covered_ -= nodes_[id].count;
    return marks_.erase(it);
}

void Catalog::setSiblings(const std::vector<size_t>& ids, bool selected) {
    if (ids.empty()) return;
    const auto container = parent(ids.front());
    const auto anchor = covering(container);
    if (anchor != root) {
        if (selected) return;
        // Split a checked ancestor only once. Keep its unrelated branches
        // and all siblings hidden by the filter, including empty folders.
        auto hint = unmark(marks_.find(nodes_[anchor].first));
        for (auto branch = container; branch != anchor; branch = parent(branch)) {
            for (auto sibling : nodes_[parent(branch)].children)
                if (sibling != branch) mark(sibling, hint);
        }
        auto excluded = ids.begin();
        for (auto child : nodes_[container].children) {
            if (excluded != ids.end() && child == *excluded) ++excluded;
            else mark(child, hint);
        }
        return;
    }
    // Visible rows are in preorder. One forward pass keeps off-screen
    // selections and replaces all descendant roots of each selected row.
    auto it = marks_.lower_bound(nodes_[ids.front()].first);
    for (auto id : ids) {
        const auto& n = nodes_[id];
        while (it != marks_.end() && *it < n.first) ++it;
        if (selected && it != marks_.end() && *it == n.first) {
            ++it;
            continue;
        }
        while (it != marks_.end() && *it < n.first + n.count) it = unmark(it);
        if (selected) mark(id, it);
    }
}

void Catalog::toggle(size_t id) {
    if (id < nodes_.size()) setSiblings({id}, !checked(id));
}

void Catalog::selectVisible(bool selected) {
    setSiblings(visible, selected);
}

void Catalog::clear() {
    marks_.clear();
    covered_ = 0;
    bytes_ = 0;
}

std::vector<size_t> Catalog::selectedIds() const {
    std::vector<size_t> ids;
    ids.reserve(marks_.size());
    for (auto start : marks_) ids.push_back(order_[start]);
    return ids;
}

gsc::gsa1::Selection Catalog::selection() const {
    gsc::gsa1::Selection paths;
    paths.reserve(marks_.size());
    for (auto start : marks_) paths.push_back(rows[order_[start]].path);
    return paths;
}
} // namespace mica::win2
