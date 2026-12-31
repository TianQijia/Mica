#pragma once
#include "../../common/picture.hpp"

namespace shp {
struct Tile { uint32_t parent,sx,sy,x,y,w,h; };

// Match exactly against earlier images, using their vector slots as IDs.
// Empty slots are allowed. The dictionary stays in memory.
std::vector<Tile> lookup(const Picture& target,
                         const std::vector<const Picture*>& candidates);

// Reconstruct a nonoverlapping tiling. Uncovered samples are black.
Picture mosaic(uint32_t w, uint32_t h, const std::vector<Tile>& tiles,
               const std::vector<const Picture*>& parents);
}
