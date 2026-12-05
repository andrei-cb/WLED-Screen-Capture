#include "leds/led_mapper.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <unordered_map>

namespace {

int round_half_up(double value) // qRound for non-negative values
{
    return static_cast<int>(value + 0.5);
}

struct Scalar {
    int r = 0, g = 0, b = 0;
};

double distance(const Scalar& a, const Scalar& b)
{
    return std::sqrt(static_cast<double>((a.r - b.r) * (a.r - b.r) + (a.g - b.g) * (a.g - b.g) +
                                         (a.b - b.b) * (a.b - b.b)));
}

} // namespace

void LedMapper::configure(std::vector<LedArea> leds, MappingType type, int reduced_pixels, int accuracy)
{
    for (auto& led : leds) {
        led.hmin = std::clamp(led.hmin, 0.0, 1.0);
        led.hmax = std::clamp(led.hmax, 0.0, 1.0);
        led.vmin = std::clamp(led.vmin, 0.0, 1.0);
        led.vmax = std::clamp(led.vmax, 0.0, 1.0);
        if (led.hmin > led.hmax)
            std::swap(led.hmin, led.hmax);
        if (led.vmin > led.vmax)
            std::swap(led.vmin, led.vmax);
    }
    leds_ = std::move(leds);
    type_ = static_cast<int>(type) >= 0 && static_cast<int>(type) < kMappingTypeCount ? type : MappingType::MulticolorMean;
    reduced_pixels_ = std::clamp(reduced_pixels, 0, 3);
    clusters_ = std::clamp(accuracy, 1, 4) + 1;
    width_ = height_ = 0; // rebuild on the next frame
    map_.clear();
}

void LedMapper::build_map(int width, int height)
{
    width_ = width;
    height_ = height;
    map_.clear();
    map_.reserve(leds_.size());

    for (const LedArea& led : leds_) {
        std::vector<int> pixels;
        if (led.hmax - led.hmin < 1e-6 || led.vmax - led.vmin < 1e-6) {
            map_.push_back(std::move(pixels)); // LEDs without an area stay black
            continue;
        }
        int min_x = round_half_up(width * led.hmin);
        int max_x = round_half_up(width * led.hmax);
        int min_y = round_half_up(height * led.vmin);
        int max_y = round_half_up(height * led.vmax);

        // At least one pixel per LED.
        min_x = std::min(min_x, width - 1);
        if (min_x == max_x)
            ++max_x;
        min_y = std::min(min_y, height - 1);
        if (min_y == max_y)
            ++max_y;
        max_x = std::min(max_x, width);
        max_y = std::min(max_y, height);

        const int total = std::abs(max_y - min_y) * std::abs(max_x - min_x);
        int step = reduced_pixels_ + 1;
        if (step == 1 && total > 1600)
            step = 2; // same safety net as Hyperion for huge areas

        pixels.reserve(static_cast<size_t>(total / (step * step) + 1));
        for (int y = min_y; y < max_y; y += step)
            for (int x = min_x; x < max_x; x += step)
                pixels.push_back(y * width + x);
        map_.push_back(std::move(pixels));
    }

    all_pixels_.resize(static_cast<size_t>(width) * height);
    std::iota(all_pixels_.begin(), all_pixels_.end(), 0);
}

void LedMapper::process(const uint8_t* rgb, int width, int height, std::vector<Rgb>& out)
{
    out.assign(leds_.size(), Rgb{});
    if (!rgb || width <= 0 || height <= 0 || leds_.empty())
        return;
    if (width != width_ || height != height_ || map_.size() != leds_.size())
        build_map(width, height);

    switch (type_) {
    case MappingType::MulticolorMean:
        for (size_t i = 0; i < map_.size(); ++i)
            out[i] = mean(rgb, map_[i]);
        break;
    case MappingType::MulticolorMeanSquared:
        for (size_t i = 0; i < map_.size(); ++i)
            out[i] = mean_squared(rgb, map_[i]);
        break;
    case MappingType::UnicolorMean:
        std::fill(out.begin(), out.end(), mean(rgb, all_pixels_));
        break;
    case MappingType::DominantColor:
        for (size_t i = 0; i < map_.size(); ++i)
            out[i] = dominant(rgb, map_[i]);
        break;
    case MappingType::UnicolorDominant:
        std::fill(out.begin(), out.end(), dominant(rgb, all_pixels_));
        break;
    case MappingType::DominantColorAdvanced:
        for (size_t i = 0; i < map_.size(); ++i)
            out[i] = dominant_advanced(rgb, map_[i]);
        break;
    case MappingType::UnicolorDominantAdvanced:
        std::fill(out.begin(), out.end(), dominant_advanced(rgb, all_pixels_));
        break;
    }
}

Rgb LedMapper::mean(const uint8_t* rgb, const std::vector<int>& pixels) const
{
    if (pixels.empty())
        return {};
    uint64_t r = 0, g = 0, b = 0;
    for (const int index : pixels) {
        const uint8_t* p = rgb + static_cast<size_t>(index) * 3;
        r += p[0];
        g += p[1];
        b += p[2];
    }
    const uint64_t n = pixels.size();
    return {static_cast<uint8_t>(r / n), static_cast<uint8_t>(g / n), static_cast<uint8_t>(b / n)};
}

Rgb LedMapper::mean_squared(const uint8_t* rgb, const std::vector<int>& pixels) const
{
    if (pixels.empty())
        return {};
    uint64_t r = 0, g = 0, b = 0;
    for (const int index : pixels) {
        const uint8_t* p = rgb + static_cast<size_t>(index) * 3;
        r += p[0] * p[0];
        g += p[1] * p[1];
        b += p[2] * p[2];
    }
    const uint64_t n = pixels.size();
    auto root = [](uint64_t v) {
        return static_cast<uint8_t>(std::min(std::lround(std::sqrt(static_cast<double>(v))), 255L));
    };
    return {root(r / n), root(g / n), root(b / n)};
}

Rgb LedMapper::dominant(const uint8_t* rgb, const std::vector<int>& pixels) const
{
    // The most frequent exact colour; on a tie the colour that reached the count first wins.
    Rgb result{};
    if (pixels.empty())
        return result;
    std::unordered_map<uint32_t, int> counts;
    counts.reserve(pixels.size());
    int best = 0;
    for (const int index : pixels) {
        const uint8_t* p = rgb + static_cast<size_t>(index) * 3;
        const uint32_t key = (uint32_t{p[0]} << 16) | (uint32_t{p[1]} << 8) | p[2];
        const int count = ++counts[key];
        if (count > best) {
            best = count;
            result = {p[0], p[1], p[2]};
        }
    }
    return result;
}

Rgb LedMapper::dominant_advanced(const uint8_t* rgb, const std::vector<int>& pixels) const
{
    // k-means with fixed start colours, as in Hyperion.
    if (pixels.empty())
        return {};
    static constexpr std::array<Scalar, 5> kStart{{{0, 0, 0}, {0, 255, 0}, {255, 255, 255}, {255, 0, 0}, {255, 255, 0}}};
    struct Cluster {
        Scalar color, next;
        int count = 0;
    };
    std::array<Cluster, 5> clusters{};
    for (int k = 0; k < clusters_; ++k)
        clusters[static_cast<size_t>(k)].next = kStart[static_cast<size_t>(k)];

    double previous = 0;
    for (int iteration = 0; iteration < 100; ++iteration) { // Hyperion loops until stable; cap it to be safe
        for (int k = 0; k < clusters_; ++k) {
            auto& c = clusters[static_cast<size_t>(k)];
            c.count = 0;
            c.color = c.next;
            c.next = {};
        }
        for (const int index : pixels) {
            const uint8_t* p = rgb + static_cast<size_t>(index) * 3;
            const Scalar pixel{p[0], p[1], p[2]};
            double nearest = 255.0 * 255.0 * 255.0;
            int cluster = 0;
            for (int k = 0; k < clusters_; ++k) {
                const double d = distance(pixel, clusters[static_cast<size_t>(k)].color);
                if (d < nearest) {
                    nearest = d;
                    cluster = k;
                }
            }
            auto& c = clusters[static_cast<size_t>(cluster)];
            ++c.count;
            c.next.r += pixel.r;
            c.next.g += pixel.g;
            c.next.b += pixel.b;
        }
        double moved = 0;
        for (int k = 0; k < clusters_; ++k) {
            auto& c = clusters[static_cast<size_t>(k)];
            if (c.count > 0) {
                c.next.r /= c.count;
                c.next.g /= c.count;
                c.next.b /= c.count;
                moved = std::max(moved, distance(c.next, c.color));
            }
        }
        if (std::fabs(moved - previous) < 1)
            break;
        previous = moved;
    }

    int best = 0;
    size_t dominant_cluster = 0;
    for (int k = 0; k < clusters_; ++k) {
        if (clusters[static_cast<size_t>(k)].count > best) {
            best = clusters[static_cast<size_t>(k)].count;
            dominant_cluster = static_cast<size_t>(k);
        }
    }
    const Scalar& c = clusters[dominant_cluster].next;
    return {static_cast<uint8_t>(c.r), static_cast<uint8_t>(c.g), static_cast<uint8_t>(c.b)};
}
