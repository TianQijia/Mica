#include "../../common/image_limits.hpp"
#include "tiles.hpp"
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <stdexcept>

namespace shp {
namespace {
constexpr uint32_t limit=32768, missing=~uint32_t{0};
constexpr uint32_t pitch=12, footprint=4, probes=8;
constexpr size_t maxAnchors=640000;

size_t countPixels(uint32_t w,uint32_t h) {
    if (!shlimit::dimensions(w,h))
        throw std::runtime_error("Invalid image dimensions in tile dictionary");
    return size_t(w)*h;
}
void check(const Picture& p) {
    if (p.rgb.size()!=countPixels(p.w,p.h)*3)
        throw std::runtime_error("Invalid RGB length in tile dictionary");
}
bool inside(const Picture& p,uint32_t x,uint32_t y,uint32_t w,uint32_t h) {
    return w && h && x<p.w && y<p.h && w<=p.w-x && h<=p.h-y;
}
const uint8_t* at(const Picture& p,uint32_t x,uint32_t y) {
    return p.rgb.data()+(size_t(y)*p.w+x)*3;
}

// A cheap 4x4 fingerprint nominates a source position only. A hit must
// survive exact row comparisons before even one pixel can be referenced.
uint32_t color(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1])<<8) | (uint32_t(p[2])<<16);
}
uint32_t signature(const Picture& p,uint32_t x,uint32_t y) {
    const uint8_t* a=at(p,x,y);
    const uint8_t* b=a+9*p.w;
    uint32_t s=color(a)*0x9e3779b1u + color(a+9);
    s=(s ^ color(b))*0x85ebca6bu + color(b+9);
    return s^(s>>16);
}

struct Anchor { uint32_t key=0, id=missing; uint16_t x=0,y=0; };

struct Dictionary {
    std::vector<Anchor> entries;
    size_t mask;
    explicit Dictionary(size_t anchors) {
        size_t n=16;
        while (n<anchors*2 && n<(1u<<20)) n*=2;
        entries.resize(n);
        mask=n-1;
    }
    void insert(const Picture& p,uint32_t id,size_t& remaining) {
        for (uint32_t y=0; remaining && y+footprint<=p.h; y+=pitch) {
            for (uint32_t x=0; remaining && x+footprint<=p.w; x+=pitch) {
                --remaining;
                const auto key=signature(p,x,y);
                for (size_t k=0;k<probes;++k) {
                    Anchor& a=entries[(key+k*(k+1)/2)&mask];
                    if (a.id==missing) { a={key,id,uint16_t(x),uint16_t(y)}; break; }
                    if (a.key==key) break;
                }
            }
        }
    }
    const Anchor* find(uint32_t key) const {
        for (size_t k=0;k<probes;++k) {
            const Anchor& a=entries[(key+k*(k+1)/2)&mask];
            if (a.id==missing) break;
            if (a.key==key) return &a;
        }
        return nullptr;
    }
};

bool matches(const Picture& src,const Picture& target,const Tile& r) {
    if (!inside(src,r.sx,r.sy,r.w,r.h)) return false;
    for (uint32_t j=0;j<r.h;++j)
        if (std::memcmp(at(src,r.sx,r.sy+j),at(target,r.x,r.y+j),r.w*3)) return false;
    return true;
}

// Fuse runs that have the same source and translation. Once a row run has
// been absorbed vertically, its output index stays valid for the next row.
std::vector<Tile> merge(const std::vector<Tile>& grid,uint32_t cols,uint32_t side) {
    std::vector<Tile> result;
    std::vector<uint32_t> above(cols,missing);
    for (size_t i=0;i<grid.size();) {
        Tile t=grid[i++];
        if (t.parent==missing) continue;
        while (i<grid.size()) {
            const Tile& b=grid[i];
            if (b.parent!=t.parent || b.y!=t.y || b.sy!=t.sy || b.sx!=t.sx+t.w) break;
            t.w+=b.w;
            ++i;
        }
        auto& idx=above[t.x/side];
        if (idx!=missing) {
            Tile& a=result[idx];
            if (a.parent==t.parent && a.y+a.h==t.y && a.w==t.w &&
                a.sx==t.sx && a.sy+a.h==t.sy) {
                a.h+=t.h;
                continue;
            }
        }
        idx=uint32_t(result.size());
        result.push_back(t);
    }
    return result;
}
} // namespace

std::vector<Tile> lookup(const Picture& t,const std::vector<const Picture*>& parents) {
    const auto n=countPixels(t.w,t.h);
    check(t);
    if (parents.size()>256) throw std::runtime_error("Too many tile candidates");
    std::vector<uint32_t> ids;
    size_t anchors=0;
    for (size_t i=parents.size();i;--i) {
        const auto* p=parents[i-1];
        if (!p || p==&t) continue;
        check(*p);
        ids.push_back(uint32_t(i-1));
        if (p->w>=footprint && p->h>=footprint)
            anchors+=((p->w-footprint)/pitch+1)*((p->h-footprint)/pitch+1);
    }
    if (ids.empty()) return {};
    size_t remaining=std::min(anchors,maxAnchors);
    Dictionary dict(remaining);
    for (const auto i:ids) dict.insert(*parents[i],i,remaining);

    // The source lattice is sparse. Testing all anchor phases within each
    // target cell also finds displacements not divisible by the cell size.
    uint32_t side=n<=512000 ? 16 : 32;
    // Larger cells keep the same record bound on 8K/16K canvases.
    while (uint64_t((t.w+side-1)/side)*((t.h+side-1)/side)>limit) side*=2;
    const uint32_t cols=(t.w+side-1)/side,rows=(t.h+side-1)/side;
    if (uint64_t(cols)*rows>limit) throw std::runtime_error("Tile grid too large");
    std::vector<Tile> grid;
    grid.reserve(size_t(cols)*rows);
    for (uint32_t y=0;y<t.h;y+=side) {
        for (uint32_t x=0;x<t.w;x+=side) {
            Tile tile{missing,0,0,x,y,std::min(side,t.w-x),std::min(side,t.h-y)};
            auto attempt=[&](uint32_t id,uint32_t sx,uint32_t sy) {
                if (tile.parent!=missing || id==missing) return;
                tile.sx=sx; tile.sy=sy;
                if (matches(*parents[id],t,tile)) tile.parent=id;
            };
            if (x) {
                const Tile& left=grid.back();
                attempt(left.parent,left.sx+left.w,left.sy);
            }
            if (y) {
                const Tile& up=grid[grid.size()-cols];
                attempt(up.parent,up.sx,up.sy+up.h);
            }
            attempt(ids.front(),x,y);
            // Bound work on a page of identical anchor signatures. The
            // direct/continuity probes above still handle flat backgrounds.
            unsigned checks=0;
            for (uint32_t j=0;j<pitch && j+footprint<=tile.h && tile.parent==missing && checks<12;++j) {
                for (uint32_t i=0;i<pitch && i+footprint<=tile.w && tile.parent==missing && checks<12;++i) {
                    const auto* a=dict.find(signature(t,x+i,y+j));
                    if (!a || a->x<i || a->y<j) continue;
                    ++checks;
                    attempt(a->id,a->x-i,a->y-j);
                }
            }
            grid.push_back(tile);
        }
    }
    // Fill holes near unaligned source edges and hash collisions by trying
    // the known displacements from the right and below, again byte-exactly.
    for (size_t i=grid.size(); i--;) {
        Tile& t0=grid[i];
        if (t0.parent!=missing) continue;
        auto retry=[&](const Tile& r) {
            if (t0.parent!=missing || r.parent==missing ||
                r.sx<r.x-t0.x || r.sy<r.y-t0.y) return;
            t0.sx=r.sx-(r.x-t0.x);
            t0.sy=r.sy-(r.y-t0.y);
            if (matches(*parents[r.parent],t,t0)) t0.parent=r.parent;
        };
        if ((i+1)%cols) retry(grid[i+1]);
        if (i+cols<grid.size()) retry(grid[i+cols]);
    }
    return merge(grid,cols,side);
}

Picture mosaic(uint32_t w,uint32_t h,const std::vector<Tile>& tiles,
               const std::vector<const Picture*>& parents) {
    const size_t pixels=countPixels(w,h);
    if (tiles.size()>limit) throw std::runtime_error("Too many tile references");
    size_t remaining=pixels;
    for (const auto& r:tiles) {
        if (r.parent>=parents.size() || !parents[r.parent] || r.x>=w || r.y>=h ||
            r.w>w-r.x || r.h>h-r.y)
            throw std::runtime_error("Invalid tile reference or destination");
        const Picture& p=*parents[r.parent];
        check(p);
        const size_t span=size_t(r.w)*r.h;
        if (!inside(p,r.sx,r.sy,r.w,r.h) || span>remaining)
            throw std::runtime_error("Invalid tile source or area");
        remaining-=span;
    }
    Picture out{w,h,Bytes(pixels*3)};
    std::vector<uint64_t> used((pixels+63)/64);
    for (const auto& r:tiles) {
        const Picture& p=*parents[r.parent];
        for (uint32_t j=0;j<r.h;++j) {
            const size_t off=size_t(r.y+j)*w+r.x;
            for (size_t i=off; i<off+r.w;) {
                const size_t last=std::min(off+r.w-1,i|size_t(63));
                const uint64_t mask=(~uint64_t{0}<<(i%64)) & (~uint64_t{0}>>(63-last%64));
                auto& word=used[i/64];
                if (word&mask) throw std::runtime_error("Overlapping tile destinations");
                word|=mask;
                i=last+1;
            }
            std::memcpy(out.rgb.data()+off*3,at(p,r.sx,r.sy+j),r.w*3);
        }
    }
    return out;
}
} // namespace shp
