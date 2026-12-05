// Self-checks for the hand-written FlatBuffers encoder, the layout math, the black bar detector and
// the WLED pipeline (classic LED layout, LED mapping, colour calibration, DDP and the WLED API parser).
// Usage: proto_test [output-dir]  - also writes the encoded messages so they can be decoded with the
// official FlatBuffers runtime.

#include "capture/black_bars.h"
#include "capture/layout.h"
#include "capture/resampler.h"
#include "leds/classic_layout.h"
#include "leds/color_calibration.h"
#include "leds/led_mapper.h"
#include "net/ddp.h"
#include "net/hyperion_proto.h"
#include "net/wled_api.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace {

int failures = 0;

void check(bool condition, const char* what)
{
    if (!condition) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

void write_file(const std::string& path, const std::vector<uint8_t>& data)
{
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(data.data()),
                                                static_cast<std::streamsize>(data.size()));
}

std::vector<uint8_t> make_reply(const std::string& error, int registered)
{
    // Reply { error (id 0), video (id 1), registered (id 2) } laid out by hand.
    std::vector<uint8_t> fb(64 + error.size(), 0);
    auto put16 = [&](size_t at, uint16_t v) { std::memcpy(fb.data() + at, &v, 2); };
    auto put32 = [&](size_t at, uint32_t v) { std::memcpy(fb.data() + at, &v, 4); };
    put32(0, 16);         // root
    put16(4, 10);         // vtable size
    put16(6, 12);         // table size
    put16(8, 4);          // error
    put16(10, 0);         // video absent
    put16(12, 8);         // registered
    put32(16, 16 - 4);    // table -> vtable
    put32(20, 28 - 20);   // error string offset
    put32(24, static_cast<uint32_t>(registered));
    put32(28, static_cast<uint32_t>(error.size()));
    std::memcpy(fb.data() + 32, error.data(), error.size());
    return fb;
}

} // namespace

int main(int argc, char** argv)
{
    const std::string dir = argc > 1 ? argv[1] : ".";

    // Image message: 4x2 gradient.
    std::vector<uint8_t> image;
    const size_t offset = proto::prepare_image_message(image, 4, 2, -1);
    check(offset == 88, "pixel offset");
    check(image.size() == 88 + 4 * 2 * 3, "image message size");
    const uint32_t size = (uint32_t{image[0]} << 24) | (uint32_t{image[1]} << 16) | (uint32_t{image[2]} << 8) | image[3];
    check(size == image.size() - 4, "size prefix");
    for (int i = 0; i < 24; ++i)
        image[offset + static_cast<size_t>(i)] = static_cast<uint8_t>(i * 10);
    write_file(dir + "/image.bin", image);
    write_file(dir + "/register.bin", proto::register_message("WLEDScreenCap", 150));
    write_file(dir + "/clear.bin", proto::clear_message(150));

    proto::Reply reply;
    const auto encoded = make_reply("Priority in use", 151);
    check(proto::parse_reply(encoded.data(), encoded.size(), reply), "parse reply");
    check(reply.error == "Priority in use", "reply error");
    check(reply.registered == 151 && reply.video == -1, "reply ints");
    check(!proto::parse_reply(encoded.data(), 6, reply), "truncated reply rejected");

    // Layout: 2560x1440 left of 1920x1080, side by side at 1/8 -> heights 180, widths 320 + 320.
    const std::vector<RECT> displays = {{0, 0, 2560, 1440}, {2560, 0, 4480, 1080}};
    const FrameLayout side = compute_layout(displays, LayoutMode::SideBySide, 8);
    check(side.width == 640 && side.height == 180, "side by side size");
    check(side.slots[1].x == 320 && side.slots[1].w == 320, "side by side slot");
    const FrameLayout arranged = compute_layout(displays, LayoutMode::Arrangement, 8);
    check(arranged.width == 560 && arranged.height == 180, "arrangement size");
    check(arranged.slots[1].x == 320 && arranged.slots[1].h == 135, "arrangement slot");
    const FrameLayout stacked = compute_layout(displays, LayoutMode::Stacked, 8);
    check(stacked.width == 320 && stacked.height == 360, "stacked size");

    // Black bars: 160x90 frame with 12-row letterbox and bright content in between.
    const int w = 160, h = 90;
    std::vector<uint8_t> frame(static_cast<size_t>(w) * h * 4, 0);
    for (int y = 12; y < h - 12; ++y)
        for (int x = 0; x < w; ++x)
            std::memset(&frame[(static_cast<size_t>(y) * w + x) * 4], 200, 3);
    // Subtitle text in the bottom bar: must not shrink the crop.
    for (int x = 60; x < 100; ++x)
        std::memset(&frame[(static_cast<size_t>(h - 6) * w + x) * 4], 255, 3);
    BlackBarDetector bars;
    bars.reset(w, h);
    const auto t0 = Clock::now();
    check(!bars.update(frame.data(), w * 4, t0), "crop not applied immediately");
    check(bars.update(frame.data(), w * 4, t0 + std::chrono::seconds(1)), "crop applied after delay");
    check(bars.crop().y == 13 && bars.crop().h == h - 26 && bars.crop().x == 0, "letterbox crop");
    // A fully black frame (fade out) keeps the crop.
    std::vector<uint8_t> black(frame.size(), 0);
    check(!bars.update(black.data(), w * 4, t0 + std::chrono::seconds(2)), "black frame ignored");
    check(bars.crop().y == 13, "crop kept on black frame");

    // Resampler: uniform colour must stay uniform when stretching.
    std::vector<uint8_t> src(8 * 4 * 4, 0);
    for (size_t i = 0; i < src.size(); i += 4) {
        src[i] = 10;
        src[i + 1] = 20;
        src[i + 2] = 30;
    }
    std::vector<uint8_t> dst(13 * 7 * 3, 0);
    Resampler resampler;
    resampler.run(src.data(), 8 * 4, 8, 4, dst.data(), 13 * 3, 13, 7);
    bool uniform = true;
    for (size_t i = 0; i < dst.size(); i += 3)
        uniform &= dst[i] == 30 && dst[i + 1] == 20 && dst[i + 2] == 10;
    check(uniform, "resampler keeps flat colour and swaps BGR to RGB");


    // ---- WLED output ----------------------------------------------------------------------------

    // Classic layout, checked against Hyperion's createClassicLedLayout() (values computed with its JS).
    auto approx = [](double a, double b) { return std::fabs(a - b) < 1e-9; };
    auto same = [&](const LedArea& a, double hmin, double hmax, double vmin, double vmax) {
        return approx(a.hmin, hmin) && approx(a.hmax, hmax) && approx(a.vmin, vmin) && approx(a.vmax, vmax);
    };
    ClassicLayout led_frame;
    led_frame.top = 71;
    led_frame.left = 21;
    led_frame.right = 21;
    led_frame.input_position = 92;
    led_frame.reverse = true;
    led_frame.h_depth = 15;
    led_frame.v_depth = 5;
    led_frame.top_left_h = 2;
    led_frame.top_right_h = 98;
    const auto leds = create_classic_layout(led_frame);
    check(leds.size() == 113, "classic layout count");
    check(same(leds[0], 0.95, 1, 0.9524, 1), "classic layout led 0");
    check(same(leds[1], 0.949, 0.999, 0.9048, 0.9524), "classic layout led 1");
    check(same(leds[20], 0.931, 0.981, 0, 0.0476), "classic layout led 20");
    check(same(leds[21], 0.9665, 0.98, 0, 0.15), "classic layout led 21");
    check(same(leds[50], 0.5744, 0.5879, 0, 0.15), "classic layout led 50");
    check(same(leds[91], 0.02, 0.0335, 0, 0.15), "classic layout led 91");
    check(same(leds[92], 0.02, 0.07, 0, 0.0476), "classic layout led 92");
    check(same(leds[112], 0.001, 0.051, 0.9524, 1), "classic layout led 112");

    ClassicLayout trapezoid;
    trapezoid.top = 10;
    trapezoid.bottom = 8;
    trapezoid.left = 5;
    trapezoid.right = 5;
    trapezoid.gap_length = 3;
    trapezoid.gap_position = 12;
    trapezoid.input_position = -4;
    trapezoid.v_depth = 7;
    trapezoid.h_depth = 10;
    trapezoid.edge_gap = 10;
    trapezoid.overlap = 2;
    trapezoid.bottom_left_h = 5;
    trapezoid.bottom_left_v = 95;
    trapezoid.bottom_right_h = 90;
    trapezoid.top_left_v = 10;
    const auto trap = create_classic_layout(trapezoid);
    check(trap.size() == 25, "trapezoid count");
    check(same(trap[0], 0.03, 0.1, 0.58, 0.77), "trapezoid led 0");
    check(same(trap[3], 0, 0.07, 0.13, 0.32), "trapezoid led 3");
    check(same(trap[9], 0.48, 0.6144, 0.05, 0.15), "trapezoid led 9");
    check(same(trap[14], 0.91, 0.98, 0.03, 0.25), "trapezoid led 14");
    check(same(trap[20], 0.3558, 0.495, 0.8688, 0.9688), "trapezoid led 20");
    check(same(trap[24], 0.04, 0.11, 0.73, 0.92), "trapezoid led 24");

    // LED index lists
    check(parse_led_indices("*").has_value(), "indices *");
    const auto ranges = parse_led_indices("0-36, 76-112,5");
    check(ranges && ranges->size() == 3 && (*ranges)[1] == std::pair{76, 112} && (*ranges)[2] == std::pair{5, 5},
          "indices ranges");
    check(!parse_led_indices("").has_value() && !parse_led_indices("5-2").has_value() &&
              !parse_led_indices("a").has_value() && !parse_led_indices("1,,2").has_value(),
          "indices rejected");

    // Colours
    check(parse_rgb("rgb(255,252,113)") == Rgb{255, 252, 113}, "rgb()");
    check(parse_rgb(" 1, 2 ,3 ") == Rgb{1, 2, 3}, "r,g,b");
    check(parse_rgb("#0a0B0c") == Rgb{10, 11, 12}, "#hex");
    check(!parse_rgb("256,0,0") && !parse_rgb("1,2") && !parse_rgb("1,2,3,4"), "bad colours rejected");
    check(kelvin_to_rgb(6600) == Rgb{255, 255, 255}, "6600 K is white");

    // Calibration: identity profile keeps colours (the 8-corner mixing truncates by at most a few steps).
    CalibrationProfile identity;
    identity.gamma_red = identity.gamma_green = identity.gamma_blue = 1.0;
    ColorCalibration calibration;
    calibration.configure({identity}, 3);
    std::vector<Rgb> colors = {{255, 255, 255}, {200, 100, 50}, {0, 0, 0}};
    calibration.apply(colors);
    auto close = [](const Rgb& a, const Rgb& b, int tolerance) {
        return std::abs(a.r - b.r) <= tolerance && std::abs(a.g - b.g) <= tolerance && std::abs(a.b - b.b) <= tolerance;
    };
    check(colors[0] == Rgb{255, 255, 255} && close(colors[1], {200, 100, 50}, 3) && colors[2] == Rgb{0, 0, 0},
          "identity calibration");

    // White point, brightness, overriding profile and hysteresis.
    CalibrationProfile warm = identity;
    warm.white = {255, 252, 113};
    CalibrationProfile dim = identity;
    dim.id = "dim";
    dim.leds = "1";
    dim.brightness = 0;
    CalibrationProfile threshold = identity;
    threshold.leds = "2";
    threshold.turn_on_threshold = 100;
    threshold.turn_off_threshold = 50;
    calibration.configure({warm, dim, threshold}, 3);
    colors = {{255, 255, 255}, {255, 255, 255}, {80, 80, 80}};
    calibration.apply(colors);
    check(colors[0] == Rgb{255, 252, 113}, "white point");
    check(colors[1] == Rgb{0, 0, 0}, "later profile overrides, brightness 0");
    check(colors[2] == Rgb{0, 0, 0}, "below turn-on threshold");
    colors = {{0, 0, 0}, {0, 0, 0}, {120, 120, 120}};
    calibration.apply(colors);
    check(close(colors[2], {120, 120, 120}, 4), "above turn-on threshold");
    colors = {{0, 0, 0}, {0, 0, 0}, {80, 80, 80}};
    calibration.apply(colors);
    check(close(colors[2], {80, 80, 80}, 4), "stays on above turn-off threshold");

    // Saturation gain 0 turns colours grey.
    CalibrationProfile grey = identity;
    grey.saturation_gain = 0.0;
    calibration.configure({grey}, 1);
    colors = {{255, 0, 0}};
    calibration.apply(colors);
    check(colors[0].r == colors[0].g && colors[0].g == colors[0].b && colors[0].r > 0, "saturation gain 0");

    // Mapper: a 20x10 image, left half red, right half blue.
    std::vector<uint8_t> picture(20 * 10 * 3, 0);
    for (int y = 0; y < 10; ++y)
        for (int x = 0; x < 20; ++x) {
            uint8_t* px = &picture[(static_cast<size_t>(y) * 20 + x) * 3];
            px[0] = x < 10 ? 200 : 0;
            px[2] = x < 10 ? 0 : 100;
        }
    LedMapper mapper;
    const std::vector<LedArea> halves = {{0, 0.5, 0, 1}, {0.5, 1, 0, 1}, {0.25, 0.75, 0, 1}};
    mapper.configure(halves, MappingType::MulticolorMean, 0, 2);
    std::vector<Rgb> mapped;
    mapper.process(picture.data(), 20, 10, mapped);
    check(mapped.size() == 3 && mapped[0] == Rgb{200, 0, 0} && mapped[1] == Rgb{0, 0, 100} &&
              mapped[2] == Rgb{100, 0, 50},
          "mean per LED");
    mapper.configure(halves, MappingType::MulticolorMeanSquared, 0, 2);
    mapper.process(picture.data(), 20, 10, mapped);
    check(mapped[2] == Rgb{141, 0, 71}, "mean squared per LED");
    mapper.configure(halves, MappingType::UnicolorMean, 0, 2);
    mapper.process(picture.data(), 20, 10, mapped);
    check(mapped[0] == Rgb{100, 0, 50} && mapped[1] == mapped[0], "unicolor mean");
    mapper.configure(halves, MappingType::DominantColor, 1, 2);
    mapper.process(picture.data(), 20, 10, mapped);
    check(mapped[0] == Rgb{200, 0, 0} && mapped[1] == Rgb{0, 0, 100}, "dominant per LED, reduced pixels");
    mapper.configure(halves, MappingType::DominantColorAdvanced, 0, 2);
    mapper.process(picture.data(), 20, 10, mapped);
    check(mapped[0] == Rgb{200, 0, 0} && mapped[1] == Rgb{0, 0, 100}, "dominant advanced per LED");

    // DDP: 1000 LEDs -> 3 packets of 480/480/40 LEDs, PUSH only on the last one.
    std::vector<uint8_t> rgb(3000);
    for (size_t i = 0; i < rgb.size(); ++i)
        rgb[i] = static_cast<uint8_t>(i);
    std::vector<std::vector<uint8_t>> packets;
    std::vector<uint8_t> scratch;
    uint8_t sequence = 15;
    ddp::build_packets(rgb.data(), rgb.size(), sequence, scratch,
                       [&](const uint8_t* data, size_t size) { packets.emplace_back(data, data + size); });
    check(packets.size() == 3, "ddp packet count");
    check(sequence == 1, "ddp sequence wraps to 1");
    if (packets.size() == 3) {
        check(packets[0].size() == 10 + 1440 && packets[2].size() == 10 + 120, "ddp packet sizes");
        check(packets[0][0] == 0x40 && packets[1][0] == 0x40 && packets[2][0] == 0x41, "ddp push flag");
        check(packets[0][2] == 0x0B && packets[0][3] == 1, "ddp type and id");
        const uint32_t ddp_offset = (uint32_t{packets[2][4]} << 24) | (uint32_t{packets[2][5]} << 16) |
                                (uint32_t{packets[2][6]} << 8) | packets[2][7];
        const uint16_t length = static_cast<uint16_t>((packets[2][8] << 8) | packets[2][9]);
        check(ddp_offset == 2880 && length == 120 && packets[2][10] == static_cast<uint8_t>(2880), "ddp offset/length");
    }

    // WLED /json/info as returned by the test device.
    const std::string info_json =
        R"({"ver":"0.13.3","vid":2208222,"leds":{"count":113,"pwr":0,"fps":30,"maxpwr":0,"maxseg":16,"seglc":[1],)"
        R"("lc":1,"rgbw":false,"wv":0,"cct":0},"str":false,"name":"WLED \"Desk\"é","udpport":21324,"live":true,)"
        R"("lm":"DDP","wifi":{"rssi":-66},"arch":"esp8266","fs":{"u":32,"t":1024,"pmt":0}})";
    const auto info = wled::parse_info(info_json);
    check(info && info->led_count == 113 && info->version == "0.13.3" && !info->rgbw && info->live &&
              info->arch == "esp8266" && info->name == "WLED \"Desk\"\xC3\xA9",
          "wled info");
    check(!wled::parse_info("{\"leds\":").has_value() && !wled::parse_info("[]").has_value(), "bad json rejected");
    const auto endpoint = wled::parse_host(" http://wled.local:8080/ ");
    check(endpoint && endpoint->host == "wled.local" && endpoint->http_port == 8080, "wled host parsing");
    check(!wled::parse_host("").has_value() && !wled::parse_host("a b").has_value(), "bad hosts rejected");

    std::printf(failures ? "%d check(s) failed\n" : "all checks passed\n", failures);
    return failures ? 1 : 0;
}
