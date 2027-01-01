#pragma once
#include <d2d1.h>

namespace mica::win2 {
enum class Icon {
    folder, archive, image, file, back, forward, search, more, add, settings, download, upload,
    sidebar, info, zoomIn, zoomOut, minus, drop, close, check, chevron, down, verify, open, grid, list
};

// Bounds are a square in DIPs. Image variants cycle green, violet, teal
// and coral. For more/minus, variant 1 omits the surrounding circle.
void drawIcon(ID2D1RenderTarget* target, Icon icon, float x, float y, float size,
              D2D1_COLOR_F foreground, unsigned variant=0);
} // namespace mica::win2
