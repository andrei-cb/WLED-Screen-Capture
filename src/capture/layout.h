#pragma once

#include "settings.h"

#include <windows.h>

#include <vector>

struct SlotRect {
    int x = 0, y = 0, w = 0, h = 0;
};

// Where every display ends up in the image sent to Hyperion.
struct FrameLayout {
    int width = 0;
    int height = 0;
    std::vector<SlotRect> slots; // same order as the input displays
};

// Computes the output image for displays with the given desktop rectangles. Every display gets a slot
// that keeps its aspect ratio; `downscale` divides the native resolution.
FrameLayout compute_layout(const std::vector<RECT>& displays, LayoutMode mode, int downscale);
