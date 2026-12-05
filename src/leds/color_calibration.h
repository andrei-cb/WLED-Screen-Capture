#pragma once

#include "leds/led_mapper.h"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// One of Hyperion's color calibration profiles ("channelAdjustment" entries), with the same units and
// defaults as its web UI.
struct CalibrationProfile {
    std::string id = "default";
    std::string leds = "*"; // "*", or indices and ranges such as "0-36,76-112"

    Rgb white{255, 255, 255};
    Rgb red{255, 0, 0};
    Rgb green{0, 255, 0};
    Rgb blue{0, 0, 255};
    Rgb cyan{0, 255, 255};
    Rgb magenta{255, 0, 255};
    Rgb yellow{255, 255, 0};

    double saturation_gain = 1.0;    // 0 .. 10
    int backlight_threshold = 0;     // % 0 .. 100
    bool backlight_colored = false;
    int turn_on_threshold = 0;       // 0 .. 255 (luminance)
    int turn_off_threshold = 0;      // 0 .. 255, never above the turn-on threshold
    int brightness = 100;            // % 0 .. 100
    int brightness_compensation = 0; // % 0 .. 100
    double brightness_gain = 1.0;    // 0.1 .. 10
    int temperature = 6600;          // K 1000 .. 40000
    double gamma_red = 2.2;          // 0.1 .. 100
    double gamma_green = 2.2;
    double gamma_blue = 2.2;

    void sanitize();
    bool operator==(const CalibrationProfile&) const = default;
};

// Parses an LED index list ("*", "5", "0-36,76-112"). Returns nullopt when malformed; indices are
// inclusive ranges, "*" is returned as {0, INT_MAX}.
std::optional<std::vector<std::pair<int, int>>> parse_led_indices(std::string_view text);

// Parses "rgb(1,2,3)", "1,2,3", "1 2 3" or "#010203".
std::optional<Rgb> parse_rgb(std::string_view text);
std::string format_rgb(const Rgb& color); // "rgb(1,2,3)"

// Port of Hyperion's MultiColorAdjustment with its ColorAdjustment / RgbTransform /
// RgbChannelAdjustment / OkhsvTransform pieces. Profiles listed later override earlier ones for the
// LEDs they share; LEDs without any profile are passed through unchanged.
class ColorCalibration {
public:
    ColorCalibration();
    ~ColorCalibration();

    void configure(const std::vector<CalibrationProfile>& profiles, int led_count);
    void apply(std::vector<Rgb>& colors); // keeps per-LED state (turn on/off hysteresis)

    int led_count() const { return static_cast<int>(assignment_.size()); }

private:
    struct Adjustment;
    std::vector<std::unique_ptr<Adjustment>> adjustments_;
    std::vector<Adjustment*> assignment_; // per LED, may be nullptr
    std::vector<uint8_t> on_state_;
};

// Exposed for tests.
Rgb kelvin_to_rgb(int temperature);
