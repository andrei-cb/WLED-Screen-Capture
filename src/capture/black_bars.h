#pragma once

#include "util.h"

#include <cstddef>
#include <cstdint>
#include <optional>

struct CropRect {
    int x = 0, y = 0, w = 0, h = 0;
};

// Finds letterbox (top/bottom) and pillarbox (left/right) bars in a small BGRA frame. A new crop only
// takes effect after it has been seen consistently, so dark scenes, fades to black and subtitles drawn
// inside the bars do not make the picture jump around.
class BlackBarDetector {
public:
    void reset(int width, int height);

    // Returns true when crop() changed.
    bool update(const uint8_t* bgra, size_t pitch, Clock::time_point now);

    const CropRect& crop() const { return current_; }
    bool pending() const { return candidate_.has_value(); }

private:
    std::optional<CropRect> detect(const uint8_t* bgra, size_t pitch) const;

    struct Candidate {
        CropRect rect;
        Clock::time_point since;
    };

    int width_ = 0;
    int height_ = 0;
    CropRect current_;
    std::optional<Candidate> candidate_;
};
