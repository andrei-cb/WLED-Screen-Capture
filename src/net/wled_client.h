#pragma once

#include "frame_exchange.h"
#include "leds/classic_layout.h"
#include "leds/color_calibration.h"
#include "leds/led_mapper.h"
#include "net/hyperion_client.h" // NetState / NetStatus
#include "net/wled_api.h"
#include "util.h"

#include <winsock2.h>

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

// Everything that turns a captured image into LED colours. Immutable once handed to the client, so
// it can be swapped while streaming.
struct LedPipelineConfig {
    std::vector<LedArea> leds;
    MappingType mapping = MappingType::MulticolorMean;
    int reduced_pixels = 0;
    int accuracy = 2;
    std::vector<CalibrationProfile> profiles;
};

struct WledConfig {
    std::string host;
    bool max_brightness = true; // set WLED's master brightness to 255 while streaming

    bool operator==(const WledConfig&) const = default;
};

// Streams LED colours straight to a WLED device with DDP. Frames come from the capture engine as raw
// RGB images; the LED mapping and colour calibration run on this client's thread.
class WledClient {
public:
    explicit WledClient(FrameExchange& exchange);
    ~WledClient();

    void start(const WledConfig& config, std::shared_ptr<const LedPipelineConfig> pipeline);
    void stop(); // hands the LEDs back to WLED (ends realtime mode, restores on/brightness)
    bool running() const { return thread_.joinable(); }

    // Applies a new layout/calibration without reconnecting.
    void set_pipeline(std::shared_ptr<const LedPipelineConfig> pipeline);

    NetStatus status() const;
    int device_led_count() const { return led_count_; }

    // The most recent colours sent, in layout order (for the preview). False when nothing new.
    bool take_colors(std::vector<Rgb>& out);

private:
    void run();
    void monitor();
    bool open_socket(const std::string& host, std::string& error);
    void close_socket();
    bool apply_device_state(std::string& error);
    void restore_device_state();
    void render(const FrameBuffer& frame);
    bool send_frame(std::string& error);
    void set_state(NetState state, std::string message);
    void connected_message();

    FrameExchange& exchange_;
    WledConfig config_;
    wled::Endpoint endpoint_;
    std::thread thread_;
    std::thread monitor_thread_;
    std::atomic<bool> stop_{false};
    std::mutex wake_mutex_;
    std::condition_variable wake_;

    SOCKET socket_ = INVALID_SOCKET;
    std::vector<uint8_t> packet_;
    std::vector<uint8_t> output_; // RGB24 for every hardware LED
    uint8_t sequence_ = 0;

    // Pipeline (shared with the UI thread through pipeline_mutex_)
    std::mutex pipeline_mutex_;
    std::shared_ptr<const LedPipelineConfig> pending_pipeline_;
    std::atomic<bool> pipeline_changed_{false};
    std::shared_ptr<const LedPipelineConfig> pipeline_; // worker thread only
    LedMapper mapper_;
    ColorCalibration calibration_;
    std::vector<Rgb> colors_;

    // Device
    std::atomic<int> led_count_{0};
    std::atomic<bool> reachable_{false};
    std::atomic<bool> reapply_state_{false};
    std::optional<wled::DeviceState> original_state_;
    std::mutex info_mutex_;
    wled::DeviceInfo info_;

    // Preview
    std::mutex colors_mutex_;
    std::vector<Rgb> preview_colors_;
    bool colors_fresh_ = false;

    std::atomic<uint64_t> bytes_sent_{0};
    std::atomic<uint64_t> frames_sent_{0};
    mutable std::mutex status_mutex_;
    NetState state_ = NetState::Stopped;
    std::string message_;
};
