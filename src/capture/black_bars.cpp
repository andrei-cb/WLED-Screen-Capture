#include "capture/black_bars.h"

#include <algorithm>
#include <cstdlib>

using namespace std::chrono_literals;

namespace {

// Channel level still considered black: covers limited-range video black and compression noise.
constexpr uint8_t kBlackLevel = 24;

// Showing more of the picture is safe and should be quick; hiding picture needs more confidence.
constexpr auto kRevealDelay = 250ms;
constexpr auto kHideDelay = 750ms;

inline bool is_black(const uint8_t* bgra)
{
    return bgra[0] <= kBlackLevel && bgra[1] <= kBlackLevel && bgra[2] <= kBlackLevel;
}

bool similar(const CropRect& a, const CropRect& b)
{
    return std::abs(a.x - b.x) <= 1 && std::abs(a.y - b.y) <= 1 && std::abs(a.w - b.w) <= 2 &&
           std::abs(a.h - b.h) <= 2;
}

// Bars thinner than ~2% are scaling seams, not letterboxing; bars beyond 35% are almost certainly a
// dark scene. Returns nullopt when the measurement should be ignored.
std::optional<int> settle_bar(int bar, int size)
{
    if (bar < std::max(2, size / 50))
        return 0;
    if (bar > size * 35 / 100)
        return std::nullopt;
    // +1 drops the row/column that downscaling blended with the bar.
    return std::min(bar + 1, size * 2 / 5);
}

} // namespace

void BlackBarDetector::reset(int width, int height)
{
    width_ = width;
    height_ = height;
    current_ = {0, 0, width, height};
    candidate_.reset();
}

std::optional<CropRect> BlackBarDetector::detect(const uint8_t* img, size_t pitch) const
{
    const int w = width_;
    const int h = height_;
    if (w < 8 || h < 8)
        return std::nullopt;

    auto row_has_content = [&](int y, int x0, int x1, int tolerance) {
        const uint8_t* p = img + static_cast<size_t>(y) * pitch + static_cast<size_t>(x0) * 4;
        int count = 0;
        for (int x = x0; x < x1; ++x, p += 4)
            if (!is_black(p) && ++count > tolerance)
                return true;
        return false;
    };

    const int row_noise = std::max(1, w / 64);
    int top = 0;
    while (top < h && !row_has_content(top, 0, w, row_noise))
        ++top;
    if (top == h)
        return std::nullopt; // fully black frame: nothing to learn from it
    int bottom = 0;
    while (bottom < h - top && !row_has_content(h - 1 - bottom, 0, w, row_noise))
        ++bottom;

    // Subtitles (or a channel logo) inside one bar make that bar look thinner. Such rows only have
    // content in the middle of the frame, while real picture rows reach the sides.
    const int side = std::max(1, w * 15 / 100);
    const int side_noise = side / 32;
    auto centered_only = [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y)
            if (row_has_content(y, 0, side, side_noise) || row_has_content(y, w - side, w, side_noise))
                return false;
        return true;
    };
    int bar_y;
    if (bottom < top && centered_only(h - top, h - bottom))
        bar_y = top;
    else if (top < bottom && centered_only(top, bottom))
        bar_y = bottom;
    else
        bar_y = std::min(top, bottom);

    int left = 0, right = 0;
    const int y0 = std::min(bar_y, h / 2);
    const int y1 = std::max(h - bar_y, y0 + 1);
    const int column_noise = std::max(1, (y1 - y0) / 64);
    auto column_has_content = [&](int x) {
        const uint8_t* p = img + static_cast<size_t>(y0) * pitch + static_cast<size_t>(x) * 4;
        int count = 0;
        for (int y = y0; y < y1; ++y, p += pitch)
            if (!is_black(p) && ++count > column_noise)
                return true;
        return false;
    };
    while (left < w && !column_has_content(left))
        ++left;
    while (right < w - left && !column_has_content(w - 1 - right))
        ++right;
    const int bar_x = std::min(left, right);

    const auto crop_y = settle_bar(bar_y, h);
    const auto crop_x = settle_bar(bar_x, w);
    if (!crop_y || !crop_x)
        return std::nullopt;
    return CropRect{*crop_x, *crop_y, w - 2 * *crop_x, h - 2 * *crop_y};
}

bool BlackBarDetector::update(const uint8_t* bgra, size_t pitch, Clock::time_point now)
{
    const auto detected = detect(bgra, pitch);
    if (!detected || similar(*detected, current_)) {
        candidate_.reset();
        return false;
    }
    if (!candidate_ || !similar(candidate_->rect, *detected)) {
        candidate_ = Candidate{*detected, now};
        return false;
    }
    const bool reveals = detected->w * detected->h > current_.w * current_.h;
    if (now - candidate_->since < (reveals ? kRevealDelay : kHideDelay))
        return false;
    current_ = *detected;
    candidate_.reset();
    return true;
}
