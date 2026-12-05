#pragma once

#include "leds/classic_layout.h"

#include <cstdint>
#include <vector>

struct Rgb {
    uint8_t r = 0, g = 0, b = 0;
    bool operator==(const Rgb&) const = default;
};

// Hyperion's "LED area assignment" (imageToLedMappingType), in the order of its web UI.
enum class MappingType : int {
    MulticolorMean = 0,         // Mean Color Simple - per LED
    MulticolorMeanSquared = 1,  // Mean Color Squared - per LED
    UnicolorMean = 2,           // Mean Color Simple - all LEDs
    DominantColor = 3,          // Dominant Color - per LED
    UnicolorDominant = 4,       // Dominant Color - all LEDs
    DominantColorAdvanced = 5,  // Dominant Color Advanced - per LED
    UnicolorDominantAdvanced = 6, // Dominant Color Advanced - all LEDs
};
constexpr int kMappingTypeCount = 7;

// Port of Hyperion's ImageToLedsMap: turns an RGB24 image into one colour per LED area.
class LedMapper {
public:
    // reduced_pixels: 0 (off) .. 3 (high) - evaluates every (n+1)th pixel. accuracy: 1..4, only used by
    // the "advanced" dominant colour modes (k-means cluster count = accuracy + 1).
    void configure(std::vector<LedArea> leds, MappingType type, int reduced_pixels, int accuracy);

    // Computes `out` (one entry per LED area). The pixel index map is rebuilt when the size changes.
    void process(const uint8_t* rgb, int width, int height, std::vector<Rgb>& out);

    size_t led_count() const { return leds_.size(); }

private:
    void build_map(int width, int height);
    Rgb mean(const uint8_t* rgb, const std::vector<int>& pixels) const;
    Rgb mean_squared(const uint8_t* rgb, const std::vector<int>& pixels) const;
    Rgb dominant(const uint8_t* rgb, const std::vector<int>& pixels) const;
    Rgb dominant_advanced(const uint8_t* rgb, const std::vector<int>& pixels) const;

    std::vector<LedArea> leds_;
    MappingType type_ = MappingType::MulticolorMean;
    int reduced_pixels_ = 0;
    int clusters_ = 3;

    int width_ = 0;
    int height_ = 0;
    std::vector<std::vector<int>> map_; // pixel indices per LED
    std::vector<int> all_pixels_;       // for the unicolor modes
};
