#pragma once

#include "capture/capture_engine.h"
#include "frame_exchange.h"
#include "host_window.h"
#include "monitors.h"
#include "net/hyperion_client.h"
#include "net/wled_api.h"
#include "net/wled_client.h"
#include "settings.h"
#include "util.h"

#include "main_window.h"

#include <windows.h>

#include <memory>
#include <optional>
#include <vector>

// Owns the application state and connects the UI, the tray icon, the capture engine and the client.
// Everything here runs on the UI thread.
class Controller {
public:
    Controller(HINSTANCE instance, bool start_hidden);
    ~Controller();

    int run();

private:
    void bind_ui();
    void load_into_ui();
    void read_from_ui();
    void save_settings();

    void refresh_monitors();
    void refresh_scale_options();
    void toggle_monitor(int index);

    void schedule_apply(std::chrono::milliseconds delay);
    void apply();
    void set_capture_requested(bool requested);

    void tick();
    void deliver_preview();
    void show_window();
    void fit_to_screen();
    void exit_app();

    CaptureConfig capture_config() const;
    ServerConfig server_config() const;
    WledConfig wled_config() const;
    std::shared_ptr<const LedPipelineConfig> pipeline_config() const;

    // WLED output
    void load_leds_into_ui();
    void read_leds_from_ui();
    void refresh_profiles();
    void edit_profile(int index, const std::string& field, const std::string& value);
    void rebuild_leds();             // layout changed: overlay geometry, summary, running client
    void schedule_pipeline_update(); // calibration changed
    void set_idle_led_colors();
    void update_led_colors();
    void update_layout_summary();
    void probe_wled();
    void on_probe_result(const std::optional<wled::DeviceInfo>& info, const std::string& error);

    // Properties and callbacks shared with the UI (the AppState global in ui/state.slint).
    const AppState& state() const { return ui_->global<AppState>(); }

    HINSTANCE instance_;
    bool start_hidden_;
    slint::ComponentHandle<MainWindow> ui_;
    Settings settings_;
    std::vector<MonitorInfo> monitors_;
    std::shared_ptr<slint::VectorModel<MonitorItem>> monitor_model_;
    std::shared_ptr<slint::VectorModel<slint::SharedString>> scale_model_;

    FrameExchange exchange_;
    PreviewSink preview_;
    CaptureEngine capture_;
    HyperionClient client_;
    WledClient wled_;
    HostWindow host_;

    slint::Timer tick_timer_;
    slint::Timer apply_timer_;
    slint::Timer display_timer_;
    slint::Timer resume_timer_;
    slint::Timer pipeline_timer_;
    slint::Timer probe_timer_;

    std::shared_ptr<slint::VectorModel<ProfileItem>> profile_model_;
    std::shared_ptr<slint::VectorModel<LedItem>> led_model_;
    std::vector<LedArea> led_areas_;
    std::vector<Rgb> led_colors_;
    bool led_colors_live_ = false;
    int detected_leds_ = 0; // hardware LED count reported by the WLED device (0 = unknown)
    uint64_t probe_generation_ = 0;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true); // guards callbacks from probe threads

    bool shown_once_ = false;
    bool capture_requested_ = false;
    bool paused_locked_ = false;
    bool paused_suspended_ = false;
    bool active_ = false;
    CaptureConfig active_capture_;
    ServerConfig active_server_;
    WledConfig active_wled_;
    OutputMode active_output_ = OutputMode::Hyperion;

    Clock::time_point last_tick_{};
    uint64_t last_frames_ = 0;
    uint64_t last_bytes_ = 0;
    std::vector<uint8_t> preview_pixels_;
};
