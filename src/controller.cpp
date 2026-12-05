#include "controller.h"

#include "application.h"

#include "capture/layout.h"
#include "log.h"

#include <dwmapi.h>
#include <shellscalingapi.h>

#pragma comment(lib, "dwmapi.lib")

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstring>
#include <format>
#include <thread>

using namespace std::chrono_literals;

namespace {

constexpr int kDownscales[] = {2, 4, 8, 16, 32};

int scale_index_for(int downscale)
{
    for (int i = 0; i < static_cast<int>(std::size(kDownscales)); ++i)
        if (kDownscales[i] == downscale)
            return i;
    return 2;
}

std::string format_bandwidth(double bytes_per_second)
{
    if (bytes_per_second >= 1024.0 * 1024.0)
        return std::format("{:.1f} MB/s", bytes_per_second / (1024.0 * 1024.0));
    return std::format("{:.0f} KB/s", bytes_per_second / 1024.0);
}

slint::Color to_slint(const Rgb& c, uint8_t alpha = 255)
{
    return slint::Color::from_argb_uint8(alpha, c.r, c.g, c.b);
}

// LED outputs are gamma-linearized for physical PWM LEDs; encode them back to sRGB for the
// on-screen preview so they match the strip's perceived color instead of being double-darkened
// by the monitor's display gamma.
slint::Color preview_led_color(const Rgb& c, uint8_t alpha = 235)
{
    static const std::array<uint8_t, 256> lut = [] {
        std::array<uint8_t, 256> table{};
        for (int i = 0; i < 256; ++i) {
            const double linear = i / 255.0;
            const double srgb = linear <= 0.0031308
                                    ? 12.92 * linear
                                    : 1.055 * std::pow(linear, 1.0 / 2.4) - 0.055;
            table[static_cast<size_t>(i)] =
                static_cast<uint8_t>(std::lround(std::clamp(srgb, 0.0, 1.0) * 255.0));
        }
        return table;
    }();
    return slint::Color::from_argb_uint8(alpha, lut[c.r], lut[c.g], lut[c.b]);
}

ColorValue color_value(const Rgb& c)
{
    return {slint::SharedString(format_rgb(c)), to_slint(c), true};
}

std::string format_decimal(double value)
{
    return std::format("{}", std::round(value * 1000.0) / 1000.0);
}

// Parses a decimal typed by the user ("2.2" or "2,2") within [min, max].
std::optional<double> parse_decimal(std::string text, double min, double max)
{
    std::erase_if(text, [](char c) { return c == ' '; });
    std::replace(text.begin(), text.end(), ',', '.');
    double value = 0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (text.empty() || ec != std::errc() || ptr != text.data() + text.size() || value < min || value > max)
        return std::nullopt;
    return value;
}

std::optional<int> parse_integer(const std::string& text)
{
    int value = 0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (text.empty() || ec != std::errc() || ptr != text.data() + text.size())
        return std::nullopt;
    return value;
}

ProfileItem make_profile_item(const CalibrationProfile& p)
{
    ProfileItem item;
    item.id = slint::SharedString(p.id);
    item.leds = slint::SharedString(p.leds);
    item.leds_valid = parse_led_indices(p.leds).has_value();
    item.white = color_value(p.white);
    item.red = color_value(p.red);
    item.green = color_value(p.green);
    item.blue = color_value(p.blue);
    item.cyan = color_value(p.cyan);
    item.magenta = color_value(p.magenta);
    item.yellow = color_value(p.yellow);
    item.saturation_gain = slint::SharedString(format_decimal(p.saturation_gain));
    item.saturation_gain_valid = true;
    item.backlight_threshold = p.backlight_threshold;
    item.backlight_colored = p.backlight_colored;
    item.turn_on = p.turn_on_threshold;
    item.turn_off = p.turn_off_threshold;
    item.brightness = p.brightness;
    item.compensation = p.brightness_compensation;
    item.brightness_gain = slint::SharedString(format_decimal(p.brightness_gain));
    item.brightness_gain_valid = true;
    item.temperature = p.temperature;
    item.gamma_red = slint::SharedString(format_decimal(p.gamma_red));
    item.gamma_red_valid = true;
    item.gamma_green = slint::SharedString(format_decimal(p.gamma_green));
    item.gamma_green_valid = true;
    item.gamma_blue = slint::SharedString(format_decimal(p.gamma_blue));
    item.gamma_blue_valid = true;
    return item;
}

// Hyperion's LED preview colours: a hue wheel, with the first three LEDs black, grey and light grey
// so the start and direction of the strip are visible.
slint::Color idle_led_color(size_t index, size_t count)
{
    if (index == 0)
        return slint::Color::from_argb_uint8(255, 0, 0, 0);
    if (index == 1)
        return slint::Color::from_argb_uint8(255, 128, 128, 128);
    if (index == 2)
        return slint::Color::from_argb_uint8(255, 169, 169, 169);
    const double h = 6.0 * static_cast<double>(index) / static_cast<double>(std::max<size_t>(1, count));
    const double x = 1.0 - std::fabs(std::fmod(h, 2.0) - 1.0);
    double r = 0, g = 0, b = 0;
    switch (static_cast<int>(h) % 6) {
    case 0: r = 1; g = x; break;
    case 1: r = x; g = 1; break;
    case 2: g = 1; b = x; break;
    case 3: g = x; b = 1; break;
    case 4: r = x; b = 1; break;
    default: r = 1; b = x; break;
    }
    return slint::Color::from_argb_uint8(190, static_cast<uint8_t>(r * 255), static_cast<uint8_t>(g * 255),
                                         static_cast<uint8_t>(b * 255));
}

} // namespace

Controller::Controller(HINSTANCE instance, bool start_hidden)
    : instance_(instance),
      start_hidden_(start_hidden),
      ui_(MainWindow::create()),
      settings_(Settings::load()),
      monitor_model_(std::make_shared<slint::VectorModel<MonitorItem>>()),
      scale_model_(std::make_shared<slint::VectorModel<slint::SharedString>>()),
      preview_([this] { slint::invoke_from_event_loop([this] { deliver_preview(); }); }),
      capture_(exchange_, preview_),
      client_(exchange_),
      wled_(exchange_),
      profile_model_(std::make_shared<slint::VectorModel<ProfileItem>>()),
      led_model_(std::make_shared<slint::VectorModel<LedItem>>())
{
    state().set_monitors(monitor_model_);
    state().set_scale_options(scale_model_);
    state().set_profiles(profile_model_);
    state().set_led_items(led_model_);

    HostWindow::Handlers handlers;
    handlers.open = [this] { show_window(); };
    handlers.toggle_capture = [this] { set_capture_requested(!capture_requested_); };
    handlers.exit = [this] { exit_app(); };
    handlers.displays_changed = [this] {
        // Display changes arrive in bursts (one per display and mode); react once they settle.
        display_timer_.start(slint::TimerMode::SingleShot, 800ms, [this] {
            refresh_monitors();
            if (active_)
                capture_.request_rebuild();
        });
    };
    handlers.session_locked = [this](bool locked) {
        hlog::info("Session {}", locked ? "locked" : "unlocked");
        paused_locked_ = locked && settings_.pause_when_locked;
        apply();
    };
    handlers.power_suspended = [this](bool suspended) {
        hlog::info("System {}", suspended ? "suspending" : "resumed");
        if (suspended) {
            resume_timer_.stop();
            paused_suspended_ = true;
            apply();
        } else {
            // Give drivers, displays and the network a moment to come back.
            resume_timer_.start(slint::TimerMode::SingleShot, 3s, [this] {
                paused_suspended_ = false;
                refresh_monitors();
                apply();
            });
        }
    };
    host_.create(instance_, std::move(handlers));

    bind_ui();
    refresh_monitors();
    load_into_ui();
    rebuild_leds();
    if (settings_.output == OutputMode::Wled)
        probe_wled();
}

Controller::~Controller()
{
    *alive_ = false;
    capture_.stop();
    client_.stop();
    wled_.stop();
}

int Controller::run()
{
    if (!start_hidden_)
        show_window();
    if (settings_.capture_on_launch)
        set_capture_requested(true);
    else
        apply();

    tick_timer_.start(slint::TimerMode::Repeated, 250ms, [this] { tick(); });
    slint::run_event_loop(slint::EventLoopMode::RunUntilQuit);
    return 0;
}

void Controller::bind_ui()
{
    state().on_toggle_capture([this] { set_capture_requested(!capture_requested_); });
    state().on_toggle_monitor([this](int index) { toggle_monitor(index); });
    state().on_settings_edited([this] {
        read_from_ui();
        save_settings();
        refresh_scale_options();
        schedule_apply(300ms);
    });
    state().on_server_edited([this] {
        read_from_ui();
        save_settings();
        schedule_apply(900ms); // wait until the user stops typing
    });
    state().on_autostart_toggled([this] {
        const bool wanted = state().get_launch_with_windows();
        if (!autostart::set_enabled(wanted))
            state().set_launch_with_windows(!wanted);
    });
    state().on_preview_toggled([this] {
        settings_.preview = state().get_preview_enabled();
        save_settings();
        tick();
    });

    state().on_output_changed([this] {
        read_from_ui();
        save_settings();
        if (settings_.output == OutputMode::Wled)
            probe_wled();
        schedule_apply(150ms);
    });
    state().on_wled_host_edited([this] {
        read_from_ui();
        save_settings();
        schedule_apply(900ms);
        probe_timer_.start(slint::TimerMode::SingleShot, 900ms, [this] { probe_wled(); });
    });
    state().on_wled_detect([this] {
        read_from_ui();
        save_settings();
        probe_wled();
    });
    state().on_layout_edited([this] {
        read_from_ui();
        save_settings();
        rebuild_leds();
    });
    state().on_calibration_edited([this] {
        read_from_ui();
        save_settings();
        schedule_pipeline_update();
    });
    state().on_profile_field_edited([this](int index, slint::SharedString field, slint::SharedString value) {
        edit_profile(index, std::string(std::string_view(field)), std::string(std::string_view(value)));
    });
    state().on_profile_added([this] {
        CalibrationProfile profile;
        profile.id = std::format("profile {}", settings_.profiles.size() + 1);
        settings_.profiles.push_back(profile);
        save_settings();
        profile_model_->push_back(make_profile_item(profile));
        schedule_pipeline_update();
    });
    state().on_profile_removed([this](int index) {
        if (index < 0 || index >= static_cast<int>(settings_.profiles.size()) || settings_.profiles.size() <= 1)
            return;
        settings_.profiles.erase(settings_.profiles.begin() + index);
        save_settings();
        profile_model_->erase(static_cast<size_t>(index));
        schedule_pipeline_update();
    });

    ui_->window().on_close_requested([this] {
        // Closing the window keeps the app running in the notification area.
        if (!settings_.tray_hint_shown) {
            settings_.tray_hint_shown = true;
            save_settings();
            host_.show_notification(L"WLED Screen Capture is still running",
                                    L"Capture continues in the background. Use the tray icon to open or exit.");
        }
        preview_.set_active(false);
        return slint::CloseRequestResponse::HideWindow;
    });
}

void Controller::load_into_ui()
{
    state().set_host(slint::SharedString(settings_.host));
    state().set_port(settings_.port);
    state().set_priority(settings_.priority);
    state().set_layout_index(static_cast<int>(settings_.layout));
    state().set_scale_index(scale_index_for(settings_.downscale));
    state().set_max_fps(static_cast<float>(settings_.max_fps));
    state().set_black_bars(settings_.black_bars);
    state().set_capture_on_launch(settings_.capture_on_launch);
    state().set_pause_when_locked(settings_.pause_when_locked);
    state().set_preview_enabled(settings_.preview);
    state().set_launch_with_windows(autostart::is_enabled());
    state().set_version(APP_VERSION);
    state().set_output_mode(static_cast<int>(settings_.output));
    state().set_wled_host(slint::SharedString(settings_.wled_host));
    state().set_wled_max_brightness(settings_.wled_max_brightness);
    state().set_show_leds(settings_.show_leds);
    state().set_led_numbers(settings_.led_numbers);
    load_leds_into_ui();
    refresh_profiles();
}

void Controller::load_leds_into_ui()
{
    const ClassicLayout& l = settings_.leds;
    state().set_led_top(l.top);
    state().set_led_bottom(l.bottom);
    state().set_led_left(l.left);
    state().set_led_right(l.right);
    state().set_led_gap_length(l.gap_length);
    state().set_led_gap_position(l.gap_position);
    state().set_led_input_position(l.input_position);
    state().set_led_reverse(l.reverse);
    state().set_led_h_depth(l.h_depth);
    state().set_led_v_depth(l.v_depth);
    state().set_led_overlap(l.overlap);
    state().set_led_edge_gap(l.edge_gap);
    state().set_pt_tl_h(l.top_left_h);
    state().set_pt_tl_v(l.top_left_v);
    state().set_pt_tr_h(l.top_right_h);
    state().set_pt_tr_v(l.top_right_v);
    state().set_pt_br_h(l.bottom_right_h);
    state().set_pt_br_v(l.bottom_right_v);
    state().set_pt_bl_h(l.bottom_left_h);
    state().set_pt_bl_v(l.bottom_left_v);
    state().set_mapping_index(settings_.mapping_type);
    state().set_reduced_index(settings_.reduced_pixels);
    state().set_accuracy(settings_.accuracy);
}

void Controller::read_leds_from_ui()
{
    ClassicLayout& l = settings_.leds;
    l.top = state().get_led_top();
    l.bottom = state().get_led_bottom();
    l.left = state().get_led_left();
    l.right = state().get_led_right();
    l.gap_length = state().get_led_gap_length();
    l.gap_position = state().get_led_gap_position();
    l.input_position = state().get_led_input_position();
    l.reverse = state().get_led_reverse();
    l.h_depth = state().get_led_h_depth();
    l.v_depth = state().get_led_v_depth();
    l.overlap = state().get_led_overlap();
    l.edge_gap = state().get_led_edge_gap();
    l.top_left_h = state().get_pt_tl_h();
    l.top_left_v = state().get_pt_tl_v();
    l.top_right_h = state().get_pt_tr_h();
    l.top_right_v = state().get_pt_tr_v();
    l.bottom_right_h = state().get_pt_br_h();
    l.bottom_right_v = state().get_pt_br_v();
    l.bottom_left_h = state().get_pt_bl_h();
    l.bottom_left_v = state().get_pt_bl_v();
    settings_.mapping_type = state().get_mapping_index();
    settings_.reduced_pixels = state().get_reduced_index();
    settings_.accuracy = state().get_accuracy();
}

void Controller::read_from_ui()
{
    settings_.host = std::string(std::string_view(state().get_host()));
    settings_.port = state().get_port();
    settings_.priority = state().get_priority();
    settings_.layout = static_cast<LayoutMode>(std::clamp(state().get_layout_index(), 0, 2));
    settings_.downscale = kDownscales[std::clamp(state().get_scale_index(), 0, static_cast<int>(std::size(kDownscales)) - 1)];
    settings_.max_fps = static_cast<int>(std::lround(state().get_max_fps()));
    settings_.black_bars = state().get_black_bars();
    settings_.capture_on_launch = state().get_capture_on_launch();
    settings_.pause_when_locked = state().get_pause_when_locked();
    settings_.preview = state().get_preview_enabled();
    settings_.output = static_cast<OutputMode>(std::clamp(state().get_output_mode(), 0, 1));
    settings_.wled_host = std::string(std::string_view(state().get_wled_host()));
    settings_.wled_max_brightness = state().get_wled_max_brightness();
    settings_.show_leds = state().get_show_leds();
    settings_.led_numbers = state().get_led_numbers();
    read_leds_from_ui();
    settings_.sanitize();
}

void Controller::save_settings()
{
    settings_.sanitize();
    settings_.save();
}

void Controller::refresh_monitors()
{
    monitors_ = enumerate_monitors();

    if (!settings_.displays_configured && !monitors_.empty()) {
        // First run: capture the primary display.
        const auto primary = std::find_if(monitors_.begin(), monitors_.end(), [](auto& m) { return m.primary; });
        settings_.monitors = {(primary != monitors_.end() ? *primary : monitors_.front()).id};
        settings_.displays_configured = true;
        save_settings();
    }

    RECT bounds{0, 0, 1, 1};
    if (!monitors_.empty()) {
        bounds = monitors_.front().bounds;
        for (const auto& m : monitors_) {
            bounds.left = std::min(bounds.left, m.bounds.left);
            bounds.top = std::min(bounds.top, m.bounds.top);
            bounds.right = std::max(bounds.right, m.bounds.right);
            bounds.bottom = std::max(bounds.bottom, m.bounds.bottom);
        }
    }
    const float bw = static_cast<float>(std::max<LONG>(1, bounds.right - bounds.left));
    const float bh = static_cast<float>(std::max<LONG>(1, bounds.bottom - bounds.top));

    std::vector<MonitorItem> items;
    for (const auto& m : monitors_) {
        MonitorItem item;
        item.id = slint::SharedString(m.id);
        item.name = slint::SharedString(m.name);
        std::string details = std::format("{} × {}", m.width(), m.height());
        if (m.refresh_hz > 0)
            details += std::format(" · {} Hz", m.refresh_hz);
        if (m.hdr)
            details += " · HDR";
        details += " · " + m.adapter;
        item.details = slint::SharedString(details);
        item.adapter = slint::SharedString(m.adapter);
        item.number = slint::SharedString(std::to_string(m.number));
        item.selected = std::find(settings_.monitors.begin(), settings_.monitors.end(), m.id) != settings_.monitors.end();
        item.primary = m.primary;
        item.rx = static_cast<float>(m.bounds.left - bounds.left) / bw;
        item.ry = static_cast<float>(m.bounds.top - bounds.top) / bh;
        item.rw = static_cast<float>(m.width()) / bw;
        item.rh = static_cast<float>(m.height()) / bh;
        items.push_back(std::move(item));
    }
    monitor_model_->set_vector(std::move(items));
    state().set_desktop_aspect(bw / bh);
    refresh_scale_options();

    std::string summary;
    for (const auto& m : monitors_)
        summary += std::format("\n  {} [{}] {}x{} at {},{} on {}", m.name, to_utf8(m.device_name), m.width(),
                               m.height(), m.bounds.left, m.bounds.top, m.adapter);
    hlog::info("Displays:{}", summary.empty() ? " none" : summary);
}

void Controller::refresh_scale_options()
{
    std::vector<RECT> rects;
    for (const auto& m : monitors_)
        if (std::find(settings_.monitors.begin(), settings_.monitors.end(), m.id) != settings_.monitors.end())
            rects.push_back(m.bounds);

    if (!rects.empty()) {
        const FrameLayout layout = compute_layout(rects, settings_.layout, 8);
        if (layout.width > 0 && layout.height > 0)
            state().set_preview_aspect(static_cast<float>(layout.width) / static_cast<float>(layout.height));
    } else {
        state().set_preview_aspect(16.0f / 9.0f);
    }

    std::vector<slint::SharedString> options;
    for (int downscale : kDownscales) {
        std::string label = std::format("1/{}", downscale);
        if (!rects.empty()) {
            const FrameLayout layout = compute_layout(rects, settings_.layout, downscale);
            label += std::format("   ·   {} × {}", layout.width, layout.height);
        }
        options.emplace_back(label);
    }
    // Update in place: replacing the model would reset the ComboBox.
    if (scale_model_->row_count() != options.size()) {
        scale_model_->set_vector(std::move(options));
    } else {
        for (size_t i = 0; i < options.size(); ++i)
            if (*scale_model_->row_data(i) != options[i])
                scale_model_->set_row_data(i, options[i]);
    }
}

void Controller::toggle_monitor(int index)
{
    if (index < 0 || index >= static_cast<int>(monitors_.size()))
        return;
    const std::string& id = monitors_[static_cast<size_t>(index)].id;
    auto it = std::find(settings_.monitors.begin(), settings_.monitors.end(), id);
    const bool selected = it == settings_.monitors.end();
    if (selected)
        settings_.monitors.push_back(id);
    else
        settings_.monitors.erase(it);
    settings_.displays_configured = true;
    save_settings();

    if (auto item = monitor_model_->row_data(static_cast<size_t>(index))) {
        item->selected = selected;
        monitor_model_->set_row_data(static_cast<size_t>(index), *item);
    }
    refresh_scale_options();
    schedule_apply(150ms);
}

void Controller::schedule_apply(std::chrono::milliseconds delay)
{
    apply_timer_.start(slint::TimerMode::SingleShot, delay, [this] { apply(); });
}

CaptureConfig Controller::capture_config() const
{
    CaptureConfig config;
    config.monitor_ids = settings_.monitors;
    config.layout = settings_.layout;
    config.downscale = settings_.downscale;
    config.max_fps = settings_.max_fps;
    config.black_bars = settings_.black_bars;
    return config;
}

ServerConfig Controller::server_config() const
{
    return {settings_.host, settings_.port, settings_.priority};
}

WledConfig Controller::wled_config() const
{
    return {settings_.wled_host, settings_.wled_max_brightness};
}

std::shared_ptr<const LedPipelineConfig> Controller::pipeline_config() const
{
    auto config = std::make_shared<LedPipelineConfig>();
    config->leds = led_areas_;
    config->mapping = static_cast<MappingType>(settings_.mapping_type);
    config->reduced_pixels = settings_.reduced_pixels;
    config->accuracy = settings_.accuracy;
    config->profiles = settings_.profiles;
    return config;
}

void Controller::set_capture_requested(bool requested)
{
    capture_requested_ = requested;
    hlog::info("Capture {}", requested ? "enabled" : "disabled");
    apply();
}

void Controller::apply()
{
    apply_timer_.stop();
    const bool should_run = capture_requested_ && !paused_locked_ && !paused_suspended_;

    if (!should_run && active_) {
        capture_.stop();
        client_.stop();
        wled_.stop();
        active_ = false;
        preview_.set_active(false);
        state().set_preview_available(false);
        set_idle_led_colors();
    } else if (should_run) {
        const CaptureConfig capture = capture_config();
        const bool output_changed = !active_ || settings_.output != active_output_;
        if (settings_.output == OutputMode::Hyperion) {
            wled_.stop();
            const ServerConfig server = server_config();
            if (output_changed || !(server == active_server_)) {
                client_.start(server);
                active_server_ = server;
            }
        } else {
            client_.stop();
            const WledConfig wled = wled_config();
            if (output_changed || !(wled == active_wled_)) {
                wled_.start(wled, pipeline_config());
                active_wled_ = wled;
            }
        }
        if (output_changed)
            set_idle_led_colors();
        active_output_ = settings_.output;
        if (!active_ || !(capture == active_capture_)) {
            capture_.start(capture);
            active_capture_ = capture;
        }
        active_ = true;
    }

    state().set_capturing(capture_requested_);
    tick();
}

void Controller::tick()
{
    const auto& window = ui_->window();
    const bool visible = window.is_visible() && !window.is_minimized();

    // Only copy frames for the preview while somebody can actually see it.
    const bool preview_wanted = visible && active_ && settings_.preview;
    if (preview_wanted != preview_.active()) {
        preview_.set_active(preview_wanted);
        if (preview_wanted)
            capture_.request_preview();
    }

    const CaptureStatus cs = capture_.status();
    const bool wled_active = active_ && active_output_ == OutputMode::Wled;
    const NetStatus ns = wled_active ? wled_.status() : client_.status();
    if (wled_active) {
        const int count = wled_.device_led_count();
        if (count > 0 && count != detected_leds_) {
            detected_leds_ = count;
            update_layout_summary();
        }
        if (visible)
            update_led_colors();
    }

    int capture_state = 0;
    std::string capture_text = "Stopped";
    std::string capture_title = "Stopped";
    if (capture_requested_ && paused_suspended_) {
        capture_state = 1;
        capture_text = "Paused while the system sleeps";
        capture_title = "Paused";
    } else if (capture_requested_ && paused_locked_) {
        capture_state = 1;
        capture_text = "Paused while locked";
        capture_title = "Paused";
    } else if (active_) {
        switch (cs.state) {
        case CaptureState::Starting:
            capture_state = 1;
            capture_text = "Starting…";
            capture_title = "Starting";
            break;
        case CaptureState::Running:
            capture_state = cs.message.empty() ? 2 : 1;
            capture_text = cs.message.empty()
                               ? std::format("Capturing {} display{}", cs.displays, cs.displays == 1 ? "" : "s")
                               : cs.message;
            capture_title = cs.message.empty() ? "Streaming" : "Running with issues";
            break;
        case CaptureState::Waiting:
            capture_state = 1;
            capture_text = cs.message;
            capture_title = "Waiting";
            break;
        case CaptureState::Error:
            capture_state = 3;
            capture_text = cs.message;
            capture_title = "Error";
            break;
        case CaptureState::Stopped:
            break;
        }
    }

    int server_state = 0;
    std::string server_text = "Not connected";
    if (active_) {
        switch (ns.state) {
        case NetState::Connecting: server_state = 1; break;
        case NetState::Connected: server_state = 2; break;
        case NetState::Error: server_state = 3; break;
        case NetState::Stopped: break;
        }
        if (ns.state != NetState::Stopped)
            server_text = ns.message;
    }

    const std::wstring tooltip =
        L"WLED Screen Capture\n" + to_wide(capture_requested_ ? capture_text : std::string("Stopped"));
    host_.set_state(capture_requested_, tooltip);

    // Rates over the time since the last tick.
    const auto now = Clock::now();
    const double seconds = std::chrono::duration<double>(now - last_tick_).count();
    if (seconds >= 0.9 || !active_) {
        const double fps = active_ && seconds > 0 ? (cs.frames - std::min(last_frames_, cs.frames)) / seconds : 0;
        const double bandwidth =
            active_ && seconds > 0 ? (ns.bytes_sent - std::min(last_bytes_, ns.bytes_sent)) / seconds : 0;
        last_tick_ = now;
        last_frames_ = cs.frames;
        last_bytes_ = ns.bytes_sent;
        if (visible) {
            state().set_stat_rate(slint::SharedString(active_ ? std::format("{:.1f} fps", fps) : "—"));
            state().set_stat_bandwidth(slint::SharedString(active_ ? format_bandwidth(bandwidth) : "—"));
        }
    }

    if (!visible)
        return;
    state().set_capture_state(capture_state);
    state().set_capture_title(slint::SharedString(capture_title));
    state().set_capture_text(slint::SharedString(capture_text));
    state().set_server_state(server_state);
    state().set_server_text(slint::SharedString(server_text));
    if (settings_.output == OutputMode::Wled) {
        const size_t leds = detected_leds_ > 0 ? static_cast<size_t>(detected_leds_) : led_areas_.size();
        state().set_stat_output(slint::SharedString(std::format("{} LEDs", leds)));
    } else {
        state().set_stat_output(slint::SharedString(
            active_ && cs.width > 0 ? std::format("{} × {}", cs.width, cs.height) : std::string("—")));
    }
    state().set_stat_time(slint::SharedString(
        active_ && cs.frames > 0 ? std::format("{:.2f} ms", cs.frame_ms) : std::string("—")));
    if (!active_)
        state().set_preview_placeholder(settings_.output == OutputMode::Wled
                                         ? "Start capture to see the LED colors sent to WLED"
                                         : "Start capture to see what is sent to Hyperion");
    else if (!state().get_preview_available())
        state().set_preview_placeholder(slint::SharedString(
            cs.state == CaptureState::Running ? std::string("Waiting for the first frame…") : capture_text));
}

void Controller::deliver_preview()
{
    int width = 0, height = 0;
    if (!preview_.take(preview_pixels_, width, height) || !preview_.active() || width <= 0 || height <= 0)
        return;
    slint::SharedPixelBuffer<slint::Rgb8Pixel> buffer(static_cast<uint32_t>(width), static_cast<uint32_t>(height));
    std::memcpy(buffer.begin(), preview_pixels_.data(), static_cast<size_t>(width) * height * 3);
    state().set_preview_image(slint::Image(buffer));
    state().set_preview_available(true);
    state().set_preview_aspect(static_cast<float>(width) / static_cast<float>(height));
    if (active_ && active_output_ == OutputMode::Wled)
        update_led_colors();
}

void Controller::show_window()
{
    if (!shown_once_) {
        shown_once_ = true;
        fit_to_screen();
    }
    ui_->show();
    auto& window = ui_->window();
    if (window.is_minimized())
        window.set_minimized(false);
    // Dark title bar in the window's own background color (Windows 11; ignored on Windows 10).
    // The native window may only exist once the event loop has run, so this is repeated from a timer.
    auto style_title_bar = [this] {
        if (HWND hwnd = ui_->window().win32_hwnd()) {
            const BOOL dark = TRUE;
            const COLORREF caption = RGB(0x13, 0x14, 0x17), text = RGB(0x9c, 0xa3, 0xaf);
            DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
            DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, &caption, sizeof(caption));
            DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &caption, sizeof(caption));
            DwmSetWindowAttribute(hwnd, DWMWA_TEXT_COLOR, &text, sizeof(text));
        }
    };
    style_title_bar();
    slint::Timer::single_shot(0ms, style_title_bar);
    if (HWND hwnd = window.win32_hwnd()) {
        if (IsIconic(hwnd))
            ShowWindow(hwnd, SW_RESTORE);
        SetForegroundWindow(hwnd);
    }
    tick();
}

// Sizes the window, before it first appears, so every setting fits without scrolling, and centers it
// on the monitor under the cursor (where the tray icon or the launch happened). On a small screen
// it is shrunk to the work area instead and the settings column scrolls.
void Controller::fit_to_screen()
{
    POINT cursor{};
    GetCursorPos(&cursor);
    HMONITOR monitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    UINT dpi_x = USER_DEFAULT_SCREEN_DPI, dpi_y = USER_DEFAULT_SCREEN_DPI;
    if (!GetMonitorInfoW(monitor, &info) || FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi_x, &dpi_y)))
        return;
    const double scale = static_cast<double>(dpi_x) / USER_DEFAULT_SCREEN_DPI;

    // Window frame (title bar and borders) at this DPI, in physical pixels.
    RECT frame{0, 0, 0, 0};
    AdjustWindowRectExForDpi(&frame, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi_x);
    const int frame_w = frame.right - frame.left;
    const int frame_h = frame.bottom - frame.top;

    const RECT& work = info.rcWork;
    const int margin = static_cast<int>(24 * scale);
    const int max_w = work.right - work.left - 2 * margin - frame_w;
    const int max_h = work.bottom - work.top - 2 * margin - frame_h;
    const int width = std::min(static_cast<int>(std::lround(ui_->get_fit_width() * scale)), max_w);
    const int height = std::min(static_cast<int>(std::lround(ui_->get_fit_height() * scale)), max_h);

    auto& window = ui_->window();
    window.set_size(slint::PhysicalSize({static_cast<uint32_t>(std::max(1, width)),
                                         static_cast<uint32_t>(std::max(1, height))}));
    window.set_position(slint::PhysicalPosition({work.left + (work.right - work.left - width - frame_w) / 2,
                                                 work.top + (work.bottom - work.top - height - frame_h) / 2}));
}

void Controller::exit_app()
{
    hlog::info("Exiting");
    tick_timer_.stop();
    capture_.stop();
    client_.stop();
    wled_.stop();
    active_ = false;
    ui_->hide();
    slint::quit_event_loop();
}

// ---- WLED output ----------------------------------------------------------------------------------

void Controller::refresh_profiles()
{
    std::vector<ProfileItem> items;
    for (const auto& profile : settings_.profiles)
        items.push_back(make_profile_item(profile));
    profile_model_->set_vector(std::move(items));
}

void Controller::edit_profile(int index, const std::string& field, const std::string& value)
{
    if (index < 0 || index >= static_cast<int>(settings_.profiles.size()))
        return;
    const size_t i = static_cast<size_t>(index);
    CalibrationProfile& p = settings_.profiles[i];
    auto item_opt = profile_model_->row_data(i);
    if (!item_opt)
        return;
    ProfileItem item = *item_opt;
    const slint::SharedString text(value);

    auto color = [&](Rgb& target, ColorValue& shown) {
        shown.text = text;
        const auto parsed = parse_rgb(value);
        shown.valid = parsed.has_value();
        if (parsed) {
            target = *parsed;
            shown.value = to_slint(*parsed);
        }
    };
    auto decimal = [&](double& target, slint::SharedString& shown, bool& valid, double min, double max) {
        shown = text;
        const auto parsed = parse_decimal(value, min, max);
        valid = parsed.has_value();
        if (parsed)
            target = *parsed;
    };
    auto integer = [&](int& target, int& shown, int min, int max) {
        if (const auto parsed = parse_integer(value)) {
            target = std::clamp(*parsed, min, max);
            shown = target;
        }
    };

    if (field == "id") {
        item.id = text;
        p.id = value;
    } else if (field == "leds") {
        item.leds = text;
        item.leds_valid = parse_led_indices(value).has_value();
        p.leds = value;
    }
    else if (field == "white") color(p.white, item.white);
    else if (field == "red") color(p.red, item.red);
    else if (field == "green") color(p.green, item.green);
    else if (field == "blue") color(p.blue, item.blue);
    else if (field == "cyan") color(p.cyan, item.cyan);
    else if (field == "magenta") color(p.magenta, item.magenta);
    else if (field == "yellow") color(p.yellow, item.yellow);
    else if (field == "saturation-gain") decimal(p.saturation_gain, item.saturation_gain, item.saturation_gain_valid, 0.0, 10.0);
    else if (field == "brightness-gain") decimal(p.brightness_gain, item.brightness_gain, item.brightness_gain_valid, 0.1, 10.0);
    else if (field == "gamma-red") decimal(p.gamma_red, item.gamma_red, item.gamma_red_valid, 0.1, 100.0);
    else if (field == "gamma-green") decimal(p.gamma_green, item.gamma_green, item.gamma_green_valid, 0.1, 100.0);
    else if (field == "gamma-blue") decimal(p.gamma_blue, item.gamma_blue, item.gamma_blue_valid, 0.1, 100.0);
    else if (field == "backlight-threshold") integer(p.backlight_threshold, item.backlight_threshold, 0, 100);
    else if (field == "backlight-colored") {
        p.backlight_colored = value == "1";
        item.backlight_colored = p.backlight_colored;
    }
    else if (field == "turn-on") integer(p.turn_on_threshold, item.turn_on, 0, 255);
    else if (field == "turn-off") integer(p.turn_off_threshold, item.turn_off, 0, 255);
    else if (field == "brightness") integer(p.brightness, item.brightness, 0, 100);
    else if (field == "compensation") integer(p.brightness_compensation, item.compensation, 0, 100);
    else if (field == "temperature") integer(p.temperature, item.temperature, 1000, 40000);
    else
        return;

    profile_model_->set_row_data(i, item);
    save_settings();
    schedule_pipeline_update();
}

void Controller::rebuild_leds()
{
    led_areas_ = create_classic_layout(settings_.leds);
    std::vector<LedItem> items;
    items.reserve(led_areas_.size());
    for (size_t i = 0; i < led_areas_.size(); ++i) {
        const LedArea& a = led_areas_[i];
        LedItem item;
        item.x = static_cast<float>(std::clamp(a.hmin, 0.0, 1.0));
        item.y = static_cast<float>(std::clamp(a.vmin, 0.0, 1.0));
        item.w = static_cast<float>(std::clamp(a.hmax, 0.0, 1.0) - item.x);
        item.h = static_cast<float>(std::clamp(a.vmax, 0.0, 1.0) - item.y);
        item.color = idle_led_color(i, led_areas_.size());
        item.label = slint::SharedString(std::to_string(i));
        items.push_back(std::move(item));
    }
    led_model_->set_vector(std::move(items));
    led_colors_live_ = false;
    update_layout_summary();
    schedule_pipeline_update();
}

void Controller::schedule_pipeline_update()
{
    pipeline_timer_.start(slint::TimerMode::SingleShot, 120ms, [this] {
        if (wled_.running())
            wled_.set_pipeline(pipeline_config());
    });
}

void Controller::set_idle_led_colors()
{
    if (!led_colors_live_)
        return;
    led_colors_live_ = false;
    const size_t count = led_model_->row_count();
    for (size_t i = 0; i < count; ++i) {
        if (auto item = led_model_->row_data(i)) {
            item->color = idle_led_color(i, count);
            led_model_->set_row_data(i, *item);
        }
    }
}

void Controller::update_led_colors()
{
    if (!wled_.take_colors(led_colors_))
        return;
    led_colors_live_ = true;
    const size_t count = std::min(led_colors_.size(), led_model_->row_count());
    for (size_t i = 0; i < count; ++i) {
        auto item = led_model_->row_data(i);
        const slint::Color color = preview_led_color(led_colors_[i]);
        if (item && item->color != color) {
            item->color = color;
            led_model_->set_row_data(i, *item);
        }
    }
}

void Controller::update_layout_summary()
{
    const int layout = static_cast<int>(led_areas_.size());
    const int device = detected_leds_;
    std::string text = std::format("{} LEDs in the layout", layout);
    bool mismatch = false;
    if (device <= 0) {
        text += ". The WLED LED count is unknown: press Detect on the Output page";
        mismatch = true;
    } else if (layout == device) {
        text += ", matching the WLED device";
    } else if (layout > device) {
        text += std::format(". WLED has {}, so the last {} are not sent", device, layout - device);
        mismatch = true;
    } else {
        text += std::format(". WLED has {}, so {} stay dark", device, device - layout);
        mismatch = true;
    }
    state().set_layout_summary(slint::SharedString(text));
    state().set_layout_mismatch(mismatch);
}

void Controller::probe_wled()
{
    probe_timer_.stop();
    const uint64_t generation = ++probe_generation_;
    const std::string host = settings_.wled_host;
    if (host.empty()) {
        state().set_wled_device_text("Enter the address of your WLED device");
        state().set_wled_device_state(0);
        return;
    }
    const auto endpoint = wled::parse_host(host);
    if (!endpoint) {
        state().set_wled_device_text("That is not a valid address");
        state().set_wled_device_state(3);
        return;
    }
    state().set_wled_device_text(slint::SharedString(std::format("Looking for WLED at {}…", host)));
    state().set_wled_device_state(1);
    std::thread([this, alive = alive_, generation, endpoint = *endpoint] {
        std::string error;
        const auto info = wled::get_info(endpoint, error);
        slint::invoke_from_event_loop([this, alive, generation, info, error] {
            if (*alive && generation == probe_generation_)
                on_probe_result(info, error);
        });
    }).detach();
}

void Controller::on_probe_result(const std::optional<wled::DeviceInfo>& info, const std::string& error)
{
    if (!info) {
        state().set_wled_device_text(slint::SharedString(error));
        state().set_wled_device_state(3);
        return;
    }
    std::string text = std::format("{} · v{} · {} LEDs", info->name, info->version, info->led_count);
    if (info->rgbw)
        text += " · RGBW";
    if (!info->arch.empty())
        text += " · " + info->arch;
    state().set_wled_device_text(slint::SharedString(text));
    state().set_wled_device_state(2);
    hlog::info("Found {}", text);

    detected_leds_ = info->led_count;
    ClassicLayout& l = settings_.leds;
    if (l.top + l.bottom + l.left + l.right == 0 && detected_leds_ > 0) {
        // Empty layout: spread the strip around a 16:9 frame as a starting point.
        const int n = detected_leds_;
        const int sides = static_cast<int>(std::lround(n * 9.0 / 50.0));
        l.left = l.right = sides;
        l.top = (n - 2 * sides + 1) / 2;
        l.bottom = n - 2 * sides - l.top;
        save_settings();
        load_leds_into_ui();
        rebuild_leds();
        return;
    }
    update_layout_summary();
}


int run_application(HINSTANCE instance, bool start_hidden)
{
    Controller controller(instance, start_hidden);
    return controller.run();
}
