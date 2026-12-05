#include "settings.h"

#include "log.h"
#include "util.h"

#include <windows.h>

#include <algorithm>
#include <bit>
#include <cctype>
#include <charconv>
#include <format>
#include <fstream>
#include <sstream>

namespace {

constexpr const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr const wchar_t* kRunValue = L"WLEDScreenCap";

std::filesystem::path settings_path()
{
    return app_data_dir() / L"settings.ini";
}

std::string_view trim(std::string_view s)
{
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
        s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
        s.remove_suffix(1);
    return s;
}

int parse_int(std::string_view s, int fallback)
{
    int value = fallback;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), value);
    return ec == std::errc() && ptr == s.data() + s.size() ? value : fallback;
}

bool parse_bool(std::string_view s, bool fallback)
{
    if (s == "1" || s == "true")
        return true;
    if (s == "0" || s == "false")
        return false;
    return fallback;
}

double parse_double(std::string_view s, double fallback)
{
    double value = fallback;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), value);
    return ec == std::errc() && ptr == s.data() + s.size() ? value : fallback;
}

// The LED layout fields, by INI key (prefixed with "leds.").
int* layout_field(ClassicLayout& l, std::string_view key)
{
    if (key == "top") return &l.top;
    if (key == "bottom") return &l.bottom;
    if (key == "left") return &l.left;
    if (key == "right") return &l.right;
    if (key == "gap_length") return &l.gap_length;
    if (key == "gap_position") return &l.gap_position;
    if (key == "input_position") return &l.input_position;
    if (key == "h_depth") return &l.h_depth;
    if (key == "v_depth") return &l.v_depth;
    if (key == "overlap") return &l.overlap;
    if (key == "edge_gap") return &l.edge_gap;
    if (key == "top_left_h") return &l.top_left_h;
    if (key == "top_left_v") return &l.top_left_v;
    if (key == "top_right_h") return &l.top_right_h;
    if (key == "top_right_v") return &l.top_right_v;
    if (key == "bottom_right_h") return &l.bottom_right_h;
    if (key == "bottom_right_v") return &l.bottom_right_v;
    if (key == "bottom_left_h") return &l.bottom_left_h;
    if (key == "bottom_left_v") return &l.bottom_left_v;
    return nullptr;
}

constexpr const char* kLayoutKeys[] = {"top", "bottom", "left", "right", "gap_length", "gap_position",
                                       "input_position", "h_depth", "v_depth", "overlap", "edge_gap",
                                       "top_left_h", "top_left_v", "top_right_h", "top_right_v",
                                       "bottom_right_h", "bottom_right_v", "bottom_left_h", "bottom_left_v"};

Rgb* profile_color(CalibrationProfile& p, std::string_view key)
{
    if (key == "white") return &p.white;
    if (key == "red") return &p.red;
    if (key == "green") return &p.green;
    if (key == "blue") return &p.blue;
    if (key == "cyan") return &p.cyan;
    if (key == "magenta") return &p.magenta;
    if (key == "yellow") return &p.yellow;
    return nullptr;
}

void load_profile_value(CalibrationProfile& p, std::string_view key, std::string_view value)
{
    if (Rgb* color = profile_color(p, key)) {
        if (const auto parsed = parse_rgb(value))
            *color = *parsed;
    }
    else if (key == "id") p.id = value;
    else if (key == "leds") p.leds = value;
    else if (key == "saturation_gain") p.saturation_gain = parse_double(value, p.saturation_gain);
    else if (key == "backlight_threshold") p.backlight_threshold = parse_int(value, p.backlight_threshold);
    else if (key == "backlight_colored") p.backlight_colored = parse_bool(value, p.backlight_colored);
    else if (key == "turn_on_threshold") p.turn_on_threshold = parse_int(value, p.turn_on_threshold);
    else if (key == "turn_off_threshold") p.turn_off_threshold = parse_int(value, p.turn_off_threshold);
    else if (key == "brightness") p.brightness = parse_int(value, p.brightness);
    else if (key == "brightness_compensation") p.brightness_compensation = parse_int(value, p.brightness_compensation);
    else if (key == "brightness_gain") p.brightness_gain = parse_double(value, p.brightness_gain);
    else if (key == "temperature") p.temperature = parse_int(value, p.temperature);
    else if (key == "gamma_red") p.gamma_red = parse_double(value, p.gamma_red);
    else if (key == "gamma_green") p.gamma_green = parse_double(value, p.gamma_green);
    else if (key == "gamma_blue") p.gamma_blue = parse_double(value, p.gamma_blue);
}

void save_profile(std::ostringstream& out, size_t index, const CalibrationProfile& p)
{
    const std::string k = "cal" + std::to_string(index) + ".";
    auto color = [](const Rgb& c) { return std::format("{},{},{}", c.r, c.g, c.b); };
    out << k << "id=" << p.id << '\n';
    out << k << "leds=" << p.leds << '\n';
    out << k << "white=" << color(p.white) << '\n';
    out << k << "red=" << color(p.red) << '\n';
    out << k << "green=" << color(p.green) << '\n';
    out << k << "blue=" << color(p.blue) << '\n';
    out << k << "cyan=" << color(p.cyan) << '\n';
    out << k << "magenta=" << color(p.magenta) << '\n';
    out << k << "yellow=" << color(p.yellow) << '\n';
    out << k << "saturation_gain=" << std::format("{}", p.saturation_gain) << '\n';
    out << k << "backlight_threshold=" << p.backlight_threshold << '\n';
    out << k << "backlight_colored=" << (p.backlight_colored ? 1 : 0) << '\n';
    out << k << "turn_on_threshold=" << p.turn_on_threshold << '\n';
    out << k << "turn_off_threshold=" << p.turn_off_threshold << '\n';
    out << k << "brightness=" << p.brightness << '\n';
    out << k << "brightness_compensation=" << p.brightness_compensation << '\n';
    out << k << "brightness_gain=" << std::format("{}", p.brightness_gain) << '\n';
    out << k << "temperature=" << p.temperature << '\n';
    out << k << "gamma_red=" << std::format("{}", p.gamma_red) << '\n';
    out << k << "gamma_green=" << std::format("{}", p.gamma_green) << '\n';
    out << k << "gamma_blue=" << std::format("{}", p.gamma_blue) << '\n';
}

} // namespace

void Settings::sanitize()
{
    host = std::string(trim(host));
    if (host.empty())
        host = "127.0.0.1";
    port = std::clamp(port, 1, 65535);
    priority = std::clamp(priority, 100, 199); // Hyperion accepts 100-199 for FlatBuffers clients
    downscale = static_cast<int>(std::bit_floor(static_cast<unsigned>(std::clamp(downscale, 2, 32))));
    max_fps = std::clamp(max_fps, 1, 240);
    if (static_cast<int>(layout) < 0 || static_cast<int>(layout) > 2)
        layout = LayoutMode::SideBySide;
    if (static_cast<int>(output) < 0 || static_cast<int>(output) > 1)
        output = OutputMode::Hyperion;
    wled_host = std::string(trim(wled_host));
    leds.sanitize();
    mapping_type = std::clamp(mapping_type, 0, kMappingTypeCount - 1);
    reduced_pixels = std::clamp(reduced_pixels, 0, 3);
    accuracy = std::clamp(accuracy, 1, 4);
    if (profiles.empty())
        profiles.emplace_back();
    for (auto& profile : profiles)
        profile.sanitize();
    std::sort(monitors.begin(), monitors.end());
    monitors.erase(std::unique(monitors.begin(), monitors.end()), monitors.end());
    std::erase(monitors, std::string());
}

Settings Settings::load()
{
    Settings s;
    std::ifstream in(settings_path(), std::ios::binary);
    if (!in) {
        hlog::info("No settings file found, using defaults");
        return s;
    }
    std::vector<CalibrationProfile> profiles;
    std::string line;
    while (std::getline(in, line)) {
        const std::string_view view = trim(line);
        if (view.empty() || view.front() == '#' || view.front() == ';')
            continue;
        const auto eq = view.find('=');
        if (eq == std::string_view::npos)
            continue;
        const std::string_view key = trim(view.substr(0, eq));
        const std::string_view value = trim(view.substr(eq + 1));

        if (key.starts_with("leds.")) {
            if (int* field = layout_field(s.leds, key.substr(5)))
                *field = parse_int(value, *field);
            else if (key == "leds.reverse")
                s.leds.reverse = parse_bool(value, s.leds.reverse);
            continue;
        }
        if (key.starts_with("cal")) {
            // calN.field
            const size_t dot = key.find('.');
            const int index = dot == std::string_view::npos ? -1 : parse_int(key.substr(3, dot - 3), -1);
            if (index >= 0 && index < 64) {
                if (profiles.size() <= static_cast<size_t>(index))
                    profiles.resize(static_cast<size_t>(index) + 1);
                load_profile_value(profiles[static_cast<size_t>(index)], key.substr(dot + 1), value);
            }
            continue;
        }

        if (key == "output") s.output = static_cast<OutputMode>(parse_int(value, 0));
        else if (key == "wled_host") s.wled_host = value;
        else if (key == "wled_max_brightness") s.wled_max_brightness = parse_bool(value, s.wled_max_brightness);
        else if (key == "mapping") s.mapping_type = parse_int(value, s.mapping_type);
        else if (key == "reduced_pixels") s.reduced_pixels = parse_int(value, s.reduced_pixels);
        else if (key == "accuracy") s.accuracy = parse_int(value, s.accuracy);
        else if (key == "show_leds") s.show_leds = parse_bool(value, s.show_leds);
        else if (key == "led_numbers") s.led_numbers = parse_bool(value, s.led_numbers);
        else if (key == "host") s.host = value;
        else if (key == "port") s.port = parse_int(value, s.port);
        else if (key == "priority") s.priority = parse_int(value, s.priority);
        else if (key == "monitor") s.monitors.emplace_back(value);
        else if (key == "displays_configured") s.displays_configured = parse_bool(value, s.displays_configured);
        else if (key == "layout") s.layout = static_cast<LayoutMode>(parse_int(value, 0));
        else if (key == "downscale") s.downscale = parse_int(value, s.downscale);
        else if (key == "max_fps") s.max_fps = parse_int(value, s.max_fps);
        else if (key == "black_bars") s.black_bars = parse_bool(value, s.black_bars);
        else if (key == "capture_on_launch") s.capture_on_launch = parse_bool(value, s.capture_on_launch);
        else if (key == "pause_when_locked") s.pause_when_locked = parse_bool(value, s.pause_when_locked);
        else if (key == "preview") s.preview = parse_bool(value, s.preview);
        else if (key == "tray_hint_shown") s.tray_hint_shown = parse_bool(value, s.tray_hint_shown);
    }
    if (!profiles.empty())
        s.profiles = std::move(profiles);
    s.sanitize();
    return s;
}

bool Settings::save() const
{
    std::ostringstream out;
    out << "# WLED Screen Capture settings\n";
    out << "output=" << static_cast<int>(output) << '\n';
    out << "host=" << host << '\n';
    out << "port=" << port << '\n';
    out << "priority=" << priority << '\n';
    out << "displays_configured=" << (displays_configured ? 1 : 0) << '\n';
    for (const auto& id : monitors)
        out << "monitor=" << id << '\n';
    out << "layout=" << static_cast<int>(layout) << '\n';
    out << "downscale=" << downscale << '\n';
    out << "max_fps=" << max_fps << '\n';
    out << "black_bars=" << (black_bars ? 1 : 0) << '\n';
    out << "capture_on_launch=" << (capture_on_launch ? 1 : 0) << '\n';
    out << "pause_when_locked=" << (pause_when_locked ? 1 : 0) << '\n';
    out << "preview=" << (preview ? 1 : 0) << '\n';
    out << "tray_hint_shown=" << (tray_hint_shown ? 1 : 0) << '\n';

    out << "\n# WLED output\n";
    out << "wled_host=" << wled_host << '\n';
    out << "wled_max_brightness=" << (wled_max_brightness ? 1 : 0) << '\n';
    out << "show_leds=" << (show_leds ? 1 : 0) << '\n';
    out << "led_numbers=" << (led_numbers ? 1 : 0) << '\n';
    ClassicLayout l = leds;
    for (const char* key : kLayoutKeys)
        out << "leds." << key << '=' << *layout_field(l, key) << '\n';
    out << "leds.reverse=" << (leds.reverse ? 1 : 0) << '\n';
    out << "mapping=" << mapping_type << '\n';
    out << "reduced_pixels=" << reduced_pixels << '\n';
    out << "accuracy=" << accuracy << '\n';
    for (size_t i = 0; i < profiles.size(); ++i)
        save_profile(out, i, profiles[i]);

    // Write to a temporary file first so a crash never leaves a truncated settings file behind.
    const auto path = settings_path();
    auto temp = path;
    temp += L".tmp";
    {
        std::ofstream file(temp, std::ios::binary | std::ios::trunc);
        if (!file)
            return false;
        const std::string data = out.str();
        file.write(data.data(), static_cast<std::streamsize>(data.size()));
        if (!file)
            return false;
    }
    if (!MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        hlog::error("Failed to save settings: {}", win32_error_text(GetLastError()));
        return false;
    }
    return true;
}

namespace autostart {

bool is_enabled()
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS)
        return false;
    const bool exists = RegQueryValueExW(key, kRunValue, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
    RegCloseKey(key);
    return exists;
}

bool set_enabled(bool enabled)
{
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) !=
        ERROR_SUCCESS)
        return false;
    LSTATUS status;
    if (enabled) {
        wchar_t exe[MAX_PATH * 2];
        const DWORD length = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
        const std::wstring command = L"\"" + std::wstring(exe, length) + L"\" --minimized";
        status = RegSetValueExW(key, kRunValue, 0, REG_SZ, reinterpret_cast<const BYTE*>(command.c_str()),
                                static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
    } else {
        status = RegDeleteValueW(key, kRunValue);
        if (status == ERROR_FILE_NOT_FOUND)
            status = ERROR_SUCCESS;
    }
    RegCloseKey(key);
    if (status != ERROR_SUCCESS)
        hlog::error("Failed to update autostart entry: {}", win32_error_text(static_cast<unsigned long>(status)));
    return status == ERROR_SUCCESS;
}

} // namespace autostart
