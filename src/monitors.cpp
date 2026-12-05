#include "monitors.h"

#include "util.h"

#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <format>
#include <map>

using Microsoft::WRL::ComPtr;

namespace {

struct TargetInfo {
    std::wstring friendly_name;
    std::wstring device_path;
    bool internal = false;
    float sdr_white_nits = 80.0f;
};

// Maps GDI device names (\\.\DISPLAY1) to the monitor behind them using the DisplayConfig API,
// which is the only reliable source for EDID friendly names and stable device paths.
std::map<std::wstring, TargetInfo> query_display_targets()
{
    std::map<std::wstring, TargetInfo> targets;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;
    LONG result;
    do {
        UINT32 path_count = 0, mode_count = 0;
        if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_count, &mode_count) != ERROR_SUCCESS)
            return targets;
        paths.resize(path_count);
        modes.resize(mode_count);
        result = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_count, paths.data(), &mode_count, modes.data(),
                                    nullptr);
        paths.resize(path_count);
    } while (result == ERROR_INSUFFICIENT_BUFFER);
    if (result != ERROR_SUCCESS)
        return targets;

    for (const auto& path : paths) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        source.header.size = sizeof(source);
        source.header.adapterId = path.sourceInfo.adapterId;
        source.header.id = path.sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS)
            continue;
        const std::wstring gdi_name = source.viewGdiDeviceName;
        if (targets.contains(gdi_name))
            continue; // cloned displays share one source; the first target names it

        TargetInfo info;
        DISPLAYCONFIG_TARGET_DEVICE_NAME target{};
        target.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
        target.header.size = sizeof(target);
        target.header.adapterId = path.targetInfo.adapterId;
        target.header.id = path.targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&target.header) == ERROR_SUCCESS) {
            info.friendly_name = target.monitorFriendlyDeviceName;
            info.device_path = target.monitorDevicePath;
            const auto tech = target.outputTechnology;
            info.internal = tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL ||
                            tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED ||
                            tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_UDI_EMBEDDED;
        }

        DISPLAYCONFIG_SDR_WHITE_LEVEL white{};
        white.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
        white.header.size = sizeof(white);
        white.header.adapterId = path.targetInfo.adapterId;
        white.header.id = path.targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&white.header) == ERROR_SUCCESS && white.SDRWhiteLevel > 0)
            info.sdr_white_nits = static_cast<float>(white.SDRWhiteLevel) / 1000.0f * 80.0f;

        targets.emplace(gdi_name, std::move(info));
    }
    return targets;
}

int display_number(std::wstring_view device_name)
{
    int value = 0;
    size_t i = device_name.size();
    while (i > 0 && iswdigit(device_name[i - 1]))
        --i;
    for (; i < device_name.size(); ++i)
        value = value * 10 + (device_name[i] - L'0');
    return value;
}

} // namespace

std::vector<MonitorInfo> enumerate_monitors()
{
    std::vector<MonitorInfo> monitors;
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
        return monitors;

    const auto targets = query_display_targets();

    ComPtr<IDXGIAdapter1> adapter;
    for (UINT a = 0; factory->EnumAdapters1(a, &adapter) != DXGI_ERROR_NOT_FOUND; ++a) {
        DXGI_ADAPTER_DESC1 adapter_desc{};
        adapter->GetDesc1(&adapter_desc);

        ComPtr<IDXGIOutput> output;
        for (UINT o = 0; adapter->EnumOutputs(o, &output) != DXGI_ERROR_NOT_FOUND; ++o) {
            DXGI_OUTPUT_DESC desc{};
            if (FAILED(output->GetDesc(&desc)) || !desc.AttachedToDesktop)
                continue;
            const std::wstring device_name = desc.DeviceName;
            if (std::any_of(monitors.begin(), monitors.end(),
                            [&](const MonitorInfo& m) { return m.device_name == device_name; }))
                continue; // hybrid GPU setups can list an output twice

            MonitorInfo m;
            m.device_name = device_name;
            m.bounds = desc.DesktopCoordinates;
            m.adapter = to_utf8(adapter_desc.Description);
            m.adapter_luid = adapter_desc.AdapterLuid;
            m.number = display_number(device_name);

            ComPtr<IDXGIOutput6> output6;
            if (SUCCEEDED(output.As(&output6))) {
                DXGI_OUTPUT_DESC1 desc1{};
                if (SUCCEEDED(output6->GetDesc1(&desc1)))
                    m.hdr = desc1.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
            }

            MONITORINFOEXW info{};
            info.cbSize = sizeof(info);
            if (GetMonitorInfoW(desc.Monitor, &info))
                m.primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;

            DEVMODEW mode{};
            mode.dmSize = sizeof(mode);
            if (EnumDisplaySettingsW(device_name.c_str(), ENUM_CURRENT_SETTINGS, &mode) &&
                mode.dmDisplayFrequency > 1)
                m.refresh_hz = static_cast<int>(mode.dmDisplayFrequency);

            bool internal = false;
            if (const auto it = targets.find(device_name); it != targets.end()) {
                m.name = to_utf8(it->second.friendly_name);
                m.id = to_utf8(it->second.device_path);
                m.sdr_white_nits = it->second.sdr_white_nits;
                internal = it->second.internal;
            }
            if (m.id.empty())
                m.id = to_utf8(device_name);
            if (m.name.empty())
                m.name = internal ? "Built-in display" : std::format("Display {}", m.number);

            monitors.push_back(std::move(m));
        }
    }

    std::sort(monitors.begin(), monitors.end(), [](const MonitorInfo& a, const MonitorInfo& b) {
        if (a.bounds.left != b.bounds.left)
            return a.bounds.left < b.bounds.left;
        return a.bounds.top < b.bounds.top;
    });
    return monitors;
}
