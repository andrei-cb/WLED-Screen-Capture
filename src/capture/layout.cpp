#include "capture/layout.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace {

// Keeps a misconfiguration (e.g. 1/2 of three 4K displays) from producing absurd frames.
constexpr int kMaxDimension = 4096;

int width_of(const RECT& r) { return std::max<int>(1, r.right - r.left); }
int height_of(const RECT& r) { return std::max<int>(1, r.bottom - r.top); }

std::vector<size_t> sorted_indices(const std::vector<RECT>& displays, bool horizontal)
{
    std::vector<size_t> order(displays.size());
    std::iota(order.begin(), order.end(), size_t{0});
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        const RECT& ra = displays[a];
        const RECT& rb = displays[b];
        if (horizontal)
            return ra.left != rb.left ? ra.left < rb.left : ra.top < rb.top;
        return ra.top != rb.top ? ra.top < rb.top : ra.left < rb.left;
    });
    return order;
}

FrameLayout side_by_side(const std::vector<RECT>& displays, double scale)
{
    FrameLayout layout;
    layout.slots.resize(displays.size());
    int max_height = 0;
    for (const auto& r : displays)
        max_height = std::max(max_height, height_of(r));
    int common = std::max(1, static_cast<int>(std::lround(max_height * scale)));

    auto place = [&] {
        int x = 0;
        for (size_t i : sorted_indices(displays, true)) {
            const RECT& r = displays[i];
            const int w = std::max(1, static_cast<int>(std::lround(double(width_of(r)) * common / height_of(r))));
            layout.slots[i] = {x, 0, w, common};
            x += w;
        }
        layout.width = x;
        layout.height = common;
    };
    place();
    if (layout.width > kMaxDimension) {
        common = std::max(1, common * kMaxDimension / layout.width);
        place();
    }
    return layout;
}

FrameLayout stacked(const std::vector<RECT>& displays, double scale)
{
    FrameLayout layout;
    layout.slots.resize(displays.size());
    int max_width = 0;
    for (const auto& r : displays)
        max_width = std::max(max_width, width_of(r));
    int common = std::max(1, static_cast<int>(std::lround(max_width * scale)));

    auto place = [&] {
        int y = 0;
        for (size_t i : sorted_indices(displays, false)) {
            const RECT& r = displays[i];
            const int h = std::max(1, static_cast<int>(std::lround(double(height_of(r)) * common / width_of(r))));
            layout.slots[i] = {0, y, common, h};
            y += h;
        }
        layout.width = common;
        layout.height = y;
    };
    place();
    if (layout.height > kMaxDimension) {
        common = std::max(1, common * kMaxDimension / layout.height);
        place();
    }
    return layout;
}

FrameLayout arrangement(const std::vector<RECT>& displays, double scale)
{
    RECT bounds = displays.front();
    for (const auto& r : displays) {
        bounds.left = std::min(bounds.left, r.left);
        bounds.top = std::min(bounds.top, r.top);
        bounds.right = std::max(bounds.right, r.right);
        bounds.bottom = std::max(bounds.bottom, r.bottom);
    }
    const double extent = std::max(width_of(bounds), height_of(bounds)) * scale;
    if (extent > kMaxDimension)
        scale *= kMaxDimension / extent;

    FrameLayout layout;
    layout.width = std::max(1, static_cast<int>(std::lround(width_of(bounds) * scale)));
    layout.height = std::max(1, static_cast<int>(std::lround(height_of(bounds) * scale)));
    layout.slots.reserve(displays.size());
    for (const auto& r : displays) {
        // Round the edges, not the sizes, so displays that touch on the desktop touch in the image too.
        const int x0 = std::clamp(static_cast<int>(std::lround((r.left - bounds.left) * scale)), 0, layout.width - 1);
        const int y0 = std::clamp(static_cast<int>(std::lround((r.top - bounds.top) * scale)), 0, layout.height - 1);
        const int x1 = std::clamp(static_cast<int>(std::lround((r.right - bounds.left) * scale)), x0 + 1, layout.width);
        const int y1 = std::clamp(static_cast<int>(std::lround((r.bottom - bounds.top) * scale)), y0 + 1, layout.height);
        layout.slots.push_back({x0, y0, x1 - x0, y1 - y0});
    }
    return layout;
}

} // namespace

FrameLayout compute_layout(const std::vector<RECT>& displays, LayoutMode mode, int downscale)
{
    if (displays.empty())
        return {};
    const double scale = 1.0 / std::max(1, downscale);
    switch (mode) {
    case LayoutMode::Stacked: return stacked(displays, scale);
    case LayoutMode::Arrangement: return arrangement(displays, scale);
    case LayoutMode::SideBySide:
    default: return side_by_side(displays, scale);
    }
}
