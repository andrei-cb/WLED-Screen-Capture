#pragma once

#include <windows.h>

#include <string>
#include <vector>

struct MonitorInfo {
    std::string id;           // stable across reboots and re-plugging (monitor device path)
    std::string name;         // friendly name reported by the monitor (EDID), e.g. "DELL U2720Q"
    std::string adapter;      // GPU description
    std::wstring device_name; // GDI device name, e.g. \\.\DISPLAY1
    LUID adapter_luid{};
    RECT bounds{};            // desktop coordinates in physical pixels, already rotated
    int number = 0;           // the N of \\.\DISPLAYN
    int refresh_hz = 0;
    bool primary = false;
    bool hdr = false;
    float sdr_white_nits = 80.0f; // SDR content brightness when HDR is on

    int width() const { return bounds.right - bounds.left; }
    int height() const { return bounds.bottom - bounds.top; }
};

// All displays attached to the desktop, ordered left to right, then top to bottom.
std::vector<MonitorInfo> enumerate_monitors();
