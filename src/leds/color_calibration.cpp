#include "leds/color_calibration.h"

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <ok_color.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <algorithm>
#include <cctype>
#include <charconv>
#include <climits>
#include <cmath>
#include <format>

namespace {

constexpr double kUint8MaxSquared = 255.0 * 255.0;

std::string_view trim(std::string_view s)
{
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
        s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
        s.remove_suffix(1);
    return s;
}

std::optional<int> to_int(std::string_view s)
{
    s = trim(s);
    int value = 0;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), value);
    if (s.empty() || ec != std::errc() || ptr != s.data() + s.size())
        return std::nullopt;
    return value;
}

uint8_t to_u8(int v)
{
    return static_cast<uint8_t>(std::clamp(v, 0, 255));
}

} // namespace

void CalibrationProfile::sanitize()
{
    if (trim(id).empty())
        id = "profile";
    saturation_gain = std::clamp(std::isfinite(saturation_gain) ? saturation_gain : 1.0, 0.0, 10.0);
    backlight_threshold = std::clamp(backlight_threshold, 0, 100);
    turn_on_threshold = std::clamp(turn_on_threshold, 0, 255);
    turn_off_threshold = std::clamp(turn_off_threshold, 0, 255);
    brightness = std::clamp(brightness, 0, 100);
    brightness_compensation = std::clamp(brightness_compensation, 0, 100);
    brightness_gain = std::clamp(std::isfinite(brightness_gain) ? brightness_gain : 1.0, 0.1, 10.0);
    temperature = std::clamp(temperature, 1000, 40000);
    for (double* gamma : {&gamma_red, &gamma_green, &gamma_blue})
        *gamma = std::clamp(std::isfinite(*gamma) ? *gamma : 2.2, 0.1, 100.0);
}

std::optional<std::vector<std::pair<int, int>>> parse_led_indices(std::string_view text)
{
    text = trim(text);
    if (text == "*")
        return std::vector<std::pair<int, int>>{{0, INT_MAX}};
    if (text.empty())
        return std::nullopt;
    std::vector<std::pair<int, int>> ranges;
    while (true) {
        const size_t comma = text.find(',');
        const std::string_view part = trim(text.substr(0, comma));
        const size_t dash = part.find('-');
        if (dash == std::string_view::npos) {
            const auto index = to_int(part);
            if (!index || *index < 0)
                return std::nullopt;
            ranges.emplace_back(*index, *index);
        } else {
            const auto first = to_int(part.substr(0, dash));
            const auto last = to_int(part.substr(dash + 1));
            if (!first || !last || *first < 0 || *last < *first)
                return std::nullopt;
            ranges.emplace_back(*first, *last);
        }
        if (comma == std::string_view::npos)
            break;
        text.remove_prefix(comma + 1);
    }
    return ranges;
}

std::optional<Rgb> parse_rgb(std::string_view text)
{
    text = trim(text);
    if (!text.empty() && text.front() == '#') {
        text.remove_prefix(1);
        if (text.size() != 6)
            return std::nullopt;
        unsigned value = 0;
        const auto [ptr, ec] = std::from_chars(text.data(), text.data() + 6, value, 16);
        if (ec != std::errc() || ptr != text.data() + 6)
            return std::nullopt;
        return Rgb{static_cast<uint8_t>(value >> 16), static_cast<uint8_t>(value >> 8), static_cast<uint8_t>(value)};
    }
    if (text.size() >= 4 && (text.substr(0, 4) == "rgb(" || text.substr(0, 4) == "RGB(")) {
        if (text.back() != ')')
            return std::nullopt;
        text = text.substr(4, text.size() - 5);
    }
    int values[3];
    int count = 0;
    size_t pos = 0;
    while (pos <= text.size() && count < 4) {
        while (pos < text.size() && (text[pos] == ',' || std::isspace(static_cast<unsigned char>(text[pos]))))
            ++pos;
        if (pos >= text.size())
            break;
        size_t end = pos;
        while (end < text.size() && text[end] != ',' && !std::isspace(static_cast<unsigned char>(text[end])))
            ++end;
        const auto value = to_int(text.substr(pos, end - pos));
        if (!value || *value < 0 || *value > 255 || count == 3)
            return std::nullopt;
        values[count++] = *value;
        pos = end;
    }
    if (count != 3)
        return std::nullopt;
    return Rgb{to_u8(values[0]), to_u8(values[1]), to_u8(values[2])};
}

std::string format_rgb(const Rgb& c)
{
    return std::format("rgb({},{},{})", c.r, c.g, c.b);
}

Rgb kelvin_to_rgb(int temperature)
{
    // Tanner Helland's approximation, as in Hyperion's KelvinToRgb.h (integer temperature / 100).
    const int t = std::clamp(temperature, 1000, 40000) / 100;
    int red, green, blue;
    if (t <= 66) {
        red = 255;
        green = static_cast<int>(99.4708025861 * std::log(t) - 161.1195681661);
    } else {
        red = static_cast<int>(329.698727446 * std::pow(t - 60, -0.1332047592));
        green = static_cast<int>(288.1221695283 * std::pow(t - 60, -0.0755148492));
    }
    if (t >= 66)
        blue = 255;
    else if (t <= 19)
        blue = 0;
    else
        blue = static_cast<int>(138.5177312231 * std::log(t - 10) - 305.0447927307);
    return {to_u8(red), to_u8(green), to_u8(blue)};
}

// ---------------------------------------------------------------------------------------------------

struct ColorCalibration::Adjustment {
    // Channel adjustment lookup tables (RgbChannelAdjustment): input level -> RGB contribution, for
    // the brightness factor the channel is used with.
    struct Channel {
        std::array<Rgb, 256> map{};
        void init(const Rgb& adjust, uint8_t brightness)
        {
            for (int input = 0; input < 256; ++input) {
                const double adjusted = brightness * input / kUint8MaxSquared;
                map[static_cast<size_t>(input)] = {to_u8(static_cast<int>(adjust.r * adjusted)),
                                                   to_u8(static_cast<int>(adjust.g * adjusted)),
                                                   to_u8(static_cast<int>(adjust.b * adjusted))};
            }
        }
    };

    Channel black, red, green, blue, cyan, magenta, yellow, white;
    std::array<uint8_t, 256> gamma_r{}, gamma_g{}, gamma_b{};
    Rgb temperature{255, 255, 255};
    uint8_t backlight_low = 0;
    bool backlight_colored = false;
    uint8_t turn_on = 0;
    uint8_t turn_off = 0;
    double saturation_gain = 1.0;
    double brightness_gain = 1.0;
    bool okhsv_identity = true;

    explicit Adjustment(const CalibrationProfile& p)
    {
        // RgbTransform: gamma
        for (int i = 0; i < 256; ++i) {
            const double v = i / 255.0;
            gamma_r[static_cast<size_t>(i)] = static_cast<uint8_t>(std::clamp(std::pow(v, p.gamma_red) * 255.0, 0.0, 255.0));
            gamma_g[static_cast<size_t>(i)] = static_cast<uint8_t>(std::clamp(std::pow(v, p.gamma_green) * 255.0, 0.0, 255.0));
            gamma_b[static_cast<size_t>(i)] = static_cast<uint8_t>(std::clamp(std::pow(v, p.gamma_blue) * 255.0, 0.0, 255.0));
        }

        // RgbTransform: backlight threshold with exponential shaping (k = 2)
        const double t = std::clamp(static_cast<double>(p.backlight_threshold), 0.0, 100.0) / 100.0;
        const double shaped = (std::pow(2.0, 2.0 * t) - 1.0) / (std::pow(2.0, 2.0) - 1.0);
        backlight_low = static_cast<uint8_t>(std::clamp(255.0 * shaped, 0.0, 255.0));
        backlight_colored = p.backlight_colored;

        // RgbTransform: brightness components
        uint8_t b_rgb = 0, b_cmy = 0, b_w = 0;
        const int brightness = p.brightness;
        if (brightness > 0) {
            const double fw = p.brightness_compensation * 2.0 / 100.0 + 1.0;
            const double fcmy = p.brightness_compensation / 100.0 + 1.0;
            const double b_in = brightness < 50 ? -0.09 * brightness + 7.5 : -0.04 * brightness + 5.0;
            b_rgb = static_cast<uint8_t>(std::ceil(std::min(255.0, 255.0 / b_in)));
            b_cmy = static_cast<uint8_t>(std::ceil(std::min(255.0, 255.0 / (b_in * fcmy))));
            b_w = static_cast<uint8_t>(std::ceil(std::min(255.0, 255.0 / (b_in * fw))));
        }

        temperature = kelvin_to_rgb(p.temperature);
        turn_on = static_cast<uint8_t>(p.turn_on_threshold);
        turn_off = static_cast<uint8_t>(std::min(p.turn_off_threshold, p.turn_on_threshold));

        saturation_gain = p.saturation_gain;
        brightness_gain = p.brightness_gain;
        okhsv_identity = saturation_gain == 1.0 && brightness_gain == 1.0;

        black.init({0, 0, 0}, 255);
        red.init(p.red, b_rgb);
        green.init(p.green, b_rgb);
        blue.init(p.blue, b_rgb);
        cyan.init(p.cyan, b_cmy);
        magenta.init(p.magenta, b_cmy);
        yellow.init(p.yellow, b_cmy);
        white.init(p.white, b_w);
    }

    void okhsv(uint8_t& r, uint8_t& g, uint8_t& b) const
    {
        const ok_color::HSV hsv = ok_color::srgb_to_okhsv({r / 255.0, g / 255.0, b / 255.0});
        const double s = std::clamp(hsv.s * saturation_gain, 0.0, 1.0);
        const double v = std::clamp(hsv.v * brightness_gain, 0.0, 1.0);
        const ok_color::RGB out = ok_color::okhsv_to_srgb({hsv.h, s, v});
        r = static_cast<uint8_t>(std::lround(std::clamp(out.r, 0.0, 1.0) * 255.0));
        g = static_cast<uint8_t>(std::lround(std::clamp(out.g, 0.0, 1.0) * 255.0));
        b = static_cast<uint8_t>(std::lround(std::clamp(out.b, 0.0, 1.0) * 255.0));
    }

    void apply(Rgb& color, uint8_t& is_on) const
    {
        uint8_t r = color.r, g = color.g, b = color.b;
        if (!okhsv_identity)
            okhsv(r, g, b);
        r = gamma_r[r];
        g = gamma_g[g];
        b = gamma_b[b];

        // Split the colour into the 8 corners of the RGB cube (trilinear weights).
        const uint32_t nr_ng = static_cast<uint32_t>((255 - r) * (255 - g));
        const uint32_t r_ng = static_cast<uint32_t>(r * (255 - g));
        const uint32_t nr_g = static_cast<uint32_t>((255 - r) * g);
        const uint32_t r_g = static_cast<uint32_t>(r * g);
        const auto w = [](uint32_t a, uint32_t c) { return static_cast<uint8_t>(a * c / kUint8MaxSquared); };

        const Rgb parts[8] = {
            black.map[w(nr_ng, 255u - b)], red.map[w(r_ng, 255u - b)],    green.map[w(nr_g, 255u - b)],
            blue.map[w(nr_ng, b)],         cyan.map[w(nr_g, b)],          magenta.map[w(r_ng, b)],
            yellow.map[w(r_g, 255u - b)],  white.map[w(r_g, b)],
        };
        int sr = 0, sg = 0, sb = 0;
        for (const Rgb& part : parts) {
            sr += part.r;
            sg += part.g;
            sb += part.b;
        }
        Rgb out{to_u8(sr), to_u8(sg), to_u8(sb)};

        // Temperature
        out.r = static_cast<uint8_t>(out.r * temperature.r / 255);
        out.g = static_cast<uint8_t>(out.g * temperature.g / 255);
        out.b = static_cast<uint8_t>(out.b * temperature.b / 255);

        // Backlight
        if (out.r + out.g + out.b < backlight_low * 3) {
            if (backlight_colored) {
                out.r = std::max(out.r, backlight_low);
                out.g = std::max(out.g, backlight_low);
                out.b = std::max(out.b, backlight_low);
            } else {
                out = {backlight_low, backlight_low, backlight_low};
            }
        }

        // Turn on/off hysteresis on Rec. 709 luminance
        const auto luminance = static_cast<uint8_t>((54u * out.r + 183u * out.g + 19u * out.b + 128u) >> 8u);
        const uint8_t threshold = is_on ? turn_off : turn_on;
        if (luminance < threshold) {
            out = {};
            is_on = 0;
        } else {
            is_on = 1;
        }
        color = out;
    }
};

ColorCalibration::ColorCalibration() = default;
ColorCalibration::~ColorCalibration() = default;

void ColorCalibration::configure(const std::vector<CalibrationProfile>& profiles, int led_count)
{
    adjustments_.clear();
    assignment_.assign(static_cast<size_t>(std::max(0, led_count)), nullptr);
    on_state_.assign(assignment_.size(), 0);

    for (CalibrationProfile profile : profiles) {
        profile.sanitize();
        const auto ranges = parse_led_indices(profile.leds);
        adjustments_.push_back(std::make_unique<Adjustment>(profile));
        if (!ranges)
            continue;
        Adjustment* adjustment = adjustments_.back().get();
        for (const auto& [first, last] : *ranges) {
            for (long long i = first; i <= last && i < led_count; ++i)
                assignment_[static_cast<size_t>(i)] = adjustment;
        }
    }
}

void ColorCalibration::apply(std::vector<Rgb>& colors)
{
    const size_t count = std::min(colors.size(), assignment_.size());
    for (size_t i = 0; i < count; ++i)
        if (const Adjustment* adjustment = assignment_[i])
            adjustment->apply(colors[i], on_state_[i]);
}
