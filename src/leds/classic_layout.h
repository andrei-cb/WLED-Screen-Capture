#pragma once

#include <vector>

// One LED's screen area, as fractions (0..1) of the captured image.
struct LedArea {
    double hmin = 0, hmax = 0, vmin = 0, vmax = 0;
};

// Hyperion's "Classic Layout (LED Frame)": LEDs around the edge of the picture. All values use the
// units of Hyperion's web UI (LED counts and percentages).
struct ClassicLayout {
    int top = 0;
    int bottom = 0;
    int left = 0;
    int right = 0;
    int gap_length = 0;     // LEDs removed from the frame (e.g. where a stand blocks the bottom edge)
    int gap_position = 0;   // first LED of the gap, counted before input position and direction apply
    int input_position = 0; // which frame LED is wired first
    bool reverse = false;

    // Advanced
    int h_depth = 8; // % of the height covered by top/bottom LEDs
    int v_depth = 5; // % of the width covered by left/right LEDs
    int overlap = 0; // %
    int edge_gap = 0; // %

    // Corners of the (possibly trapezoid) frame, in % of width (h) and height (v).
    int top_left_h = 0, top_left_v = 0;
    int top_right_h = 100, top_right_v = 0;
    int bottom_right_h = 100, bottom_right_v = 100;
    int bottom_left_h = 0, bottom_left_v = 100;

    void sanitize();
    bool operator==(const ClassicLayout&) const = default;
};

// Port of createClassicLedLayout() from Hyperion's web UI (assets/webconfig/js/content_leds.js).
// LED 0 is the first LED on the wire.
std::vector<LedArea> create_classic_layout(const ClassicLayout& layout);
