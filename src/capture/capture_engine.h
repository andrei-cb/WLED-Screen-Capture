#pragma once

#include "capture/duplication.h"
#include "capture/layout.h"
#include "frame_exchange.h"
#include "settings.h"

#include <windows.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct CaptureConfig {
    std::vector<std::string> monitor_ids;
    LayoutMode layout = LayoutMode::SideBySide;
    int downscale = 8;
    int max_fps = 30;
    bool black_bars = true;

    bool operator==(const CaptureConfig&) const = default;
};

enum class CaptureState { Stopped, Starting, Running, Waiting, Error };

struct CaptureStatus {
    CaptureState state = CaptureState::Stopped;
    std::string message;
    int width = 0;
    int height = 0;
    int displays = 0;
    uint64_t frames = 0;   // frames published since start
    double frame_ms = 0.0; // average time from a new desktop frame to a published image
};

// Owns the capture thread: duplicates the selected displays, downscales them on the GPU, removes black
// bars, composes the final RGB frame and hands it to the network thread (and the preview).
class CaptureEngine {
public:
    CaptureEngine(FrameExchange& exchange, PreviewSink& preview);
    ~CaptureEngine();

    void start(const CaptureConfig& config);
    void stop();
    bool running() const { return thread_.joinable(); }

    void request_rebuild() { rebuild_requested_ = true; } // display configuration changed
    void request_preview() { preview_requested_ = true; } // push the current image to the preview

    CaptureStatus status() const;

private:
    void run();
    bool rebuild();
    void teardown();
    void process_and_publish(Clock::time_point now);
    void publish();
    void send_preview(Clock::time_point now);
    void wait_until(Clock::time_point deadline);
    void set_status(CaptureState state, std::string message);

    FrameExchange& exchange_;
    PreviewSink& preview_;
    CaptureConfig config_;

    std::thread thread_;
    std::atomic<bool> stop_{false};
    std::atomic<bool> rebuild_requested_{false};
    std::atomic<bool> preview_requested_{false};
    HANDLE stop_event_ = nullptr;
    HANDLE timer_ = nullptr;

    std::vector<std::shared_ptr<GpuDevice>> gpus_;
    std::vector<std::unique_ptr<DuplicationSource>> sources_;
    FrameLayout layout_;
    std::vector<uint8_t> composite_; // the current output image (RGB24)
    uint64_t layout_id_ = 0;
    uint64_t seq_ = 0;
    uint64_t frames_ = 0;
    double frame_ms_ = 0.0;
    bool preview_dirty_ = false;
    Clock::time_point last_preview_{};

    mutable std::mutex status_mutex_;
    CaptureStatus status_;
};
