#pragma once

#include "leds/classic_layout.h"
#include "leds/color_calibration.h"

#include <string>
#include <vector>

enum class LayoutMode : int {
    SideBySide = 0,  // displays next to each other, scaled to a common height
    Stacked = 1,     // displays on top of each other, scaled to a common width
    Arrangement = 2, // displays placed as arranged in the Windows display settings
};

enum class OutputMode : int {
    Hyperion = 0, // FlatBuffers stream to a Hyperion server
    Wled = 1,     // LED colours straight to a WLED device (DDP)
};

struct Settings {
    OutputMode output = OutputMode::Wled;

    std::string host = "127.0.0.1";
    int port = 19400;
    int priority = 150;

    std::vector<std::string> monitors; // stable monitor ids (see MonitorInfo::id)
    bool displays_configured = false;  // false until the first display selection was made

    LayoutMode layout = LayoutMode::SideBySide;
    int downscale = 8; // power of two: 2, 4, 8, 16 or 32
    int max_fps = 30;
    bool black_bars = true;

    // WLED output
    std::string wled_host;
    bool wled_max_brightness = true;
    ClassicLayout leds;
    int mapping_type = 0;   // MappingType
    int reduced_pixels = 0; // 0 .. 3
    int accuracy = 2;       // 1 .. 4
    std::vector<CalibrationProfile> profiles{CalibrationProfile{}};
    bool show_leds = true;    // draw the LED areas over the preview
    bool led_numbers = false; // show LED indices in the preview

    bool capture_on_launch = true;
    bool pause_when_locked = true;
    bool preview = true;
    bool tray_hint_shown = false;

    void sanitize();

    static Settings load();
    bool save() const;
};

// "Launch with Windows" lives in the per-user Run key instead of the settings file.
namespace autostart {
bool is_enabled();
bool set_enabled(bool enabled);
} // namespace autostart
