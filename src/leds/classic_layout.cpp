#include "leds/classic_layout.h"

#include <algorithm>
#include <cmath>

namespace {

// Same rounding as the web UI: 4 decimals, halves rounded up (Math.round).
double round4(double value)
{
    return std::floor(value * 10000.0 + 0.5) / 10000.0;
}

double clamp01(double value)
{
    return std::clamp(value, 0.0, 1.0);
}

} // namespace

void ClassicLayout::sanitize()
{
    constexpr int kMaxLeds = 4096;
    top = std::clamp(top, 0, kMaxLeds);
    bottom = std::clamp(bottom, 0, kMaxLeds);
    left = std::clamp(left, 0, kMaxLeds);
    right = std::clamp(right, 0, kMaxLeds);
    gap_length = std::clamp(gap_length, 0, 4 * kMaxLeds);
    gap_position = std::clamp(gap_position, 0, 4 * kMaxLeds);
    input_position = std::clamp(input_position, -4 * kMaxLeds, 4 * kMaxLeds);
    h_depth = std::clamp(h_depth, 1, 100);
    v_depth = std::clamp(v_depth, 1, 100);
    overlap = std::clamp(overlap, 0, 100);
    edge_gap = std::clamp(edge_gap, 0, 100);
    for (int* point : {&top_left_h, &top_left_v, &top_right_h, &top_right_v, &bottom_right_h, &bottom_right_v,
                       &bottom_left_h, &bottom_left_v})
        *point = std::clamp(*point, 0, 100);
}

std::vector<LedArea> create_classic_layout(const ClassicLayout& p)
{
    const double h_depth = p.h_depth / 100.0;
    const double v_depth = p.v_depth / 100.0;
    const double overlap = p.overlap / 100.0;
    const double edge_v_gap = p.edge_gap / 100.0 / 2.0;
    const double edge_h_gap = edge_v_gap / (16.0 / 9.0);

    const double tlh = p.top_left_h / 100.0, tlv = p.top_left_v / 100.0;
    const double trh = p.top_right_h / 100.0, trv = p.top_right_v / 100.0;
    const double brh = p.bottom_right_h / 100.0, brv = p.bottom_right_v / 100.0;
    const double blh = p.bottom_left_h / 100.0, blv = p.bottom_left_v / 100.0;

    auto grow = [&](double v) { return clamp01(v + overlap); };
    auto shrink = [&](double v) { return clamp01(v - overlap); };

    std::vector<LedArea> leds;
    leds.reserve(static_cast<size_t>(p.top + p.right + p.bottom + p.left));
    auto add = [&](double hmin, double hmax, double vmin, double vmax) {
        leds.push_back({round4(hmin), round4(hmax), round4(vmin), round4(vmax)});
    };

    // Clockwise, starting at the top left corner.
    if (p.top > 0) {
        const double steph = (trh - tlh - 2 * edge_h_gap) / p.top;
        const double stepv = (trv - tlv) / p.top;
        for (int i = 0; i < p.top; ++i) {
            const double vmin = tlv + stepv * i;
            add(shrink(tlh + steph * i + edge_h_gap), grow(tlh + steph * (i + 1) + edge_h_gap), vmin, vmin + h_depth);
        }
    }
    if (p.right > 0) {
        const double steph = (brh - trh) / p.right;
        const double stepv = (brv - trv - 2 * edge_v_gap) / p.right;
        for (int i = 0; i < p.right; ++i) {
            const double hmax = trh + steph * (i + 1);
            add(hmax - v_depth, hmax, shrink(trv + stepv * i + edge_v_gap), grow(trv + stepv * (i + 1) + edge_v_gap));
        }
    }
    if (p.bottom > 0) {
        const double steph = (brh - blh - 2 * edge_h_gap) / p.bottom;
        const double stepv = (brv - blv) / p.bottom;
        for (int i = p.bottom - 1; i >= 0; --i) {
            const double vmax = blv + stepv * i;
            add(shrink(blh + steph * i + edge_h_gap), grow(blh + steph * (i + 1) + edge_h_gap), vmax - h_depth, vmax);
        }
    }
    if (p.left > 0) {
        const double steph = (blh - tlh) / p.left;
        const double stepv = (blv - tlv - 2 * edge_v_gap) / p.left;
        for (int i = p.left - 1; i >= 0; --i) {
            const double hmin = tlh + steph * i;
            add(hmin, hmin + v_depth, shrink(tlv + stepv * i + edge_v_gap), grow(tlv + stepv * (i + 1) + edge_v_gap));
        }
    }

    // Gap: LEDs that are left out of the frame.
    const int count = static_cast<int>(leds.size());
    if (p.gap_length > 0 && count > 1) {
        const int length = std::min(p.gap_length, count - 1);
        const int position = std::clamp(p.gap_position, 0, count - length);
        leds.erase(leds.begin() + position, leds.begin() + position + length);
    }

    // Input position: which LED is first on the wire. Positive values rotate left, like the web UI.
    if (!leds.empty() && p.input_position != 0) {
        const int n = static_cast<int>(leds.size());
        const int shift = ((p.input_position % n) + n) % n;
        std::rotate(leds.begin(), leds.begin() + shift, leds.end());
    }

    if (p.reverse)
        std::reverse(leds.begin(), leds.end());
    return leds;
}
