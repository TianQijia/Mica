#pragma once
#include "../../common/picture.hpp"

namespace shp {
// parent indexes the supplied vector, including any null slots.
// Rectangles are opaque and are drawn in order over RGB(247,251,255).
struct Layer { uint32_t parent,x,y,w,h; };

// Equal-size layers are copied exactly. Scale-up uses a separable Q22
// Mitchell filter with a single final rounding step. Invalid input throws.
Picture compose(uint32_t w, uint32_t h, const std::vector<Layer>& layers,
                const std::vector<const Picture*>& parents);

// Returns a prediction, not a claim of exact reconstruction. The caller must
// encode any residual and choose whether the combined cost beats standalone.
std::vector<Layer> discover(const Picture& target,
                            const std::vector<const Picture*>& candidates);
}
