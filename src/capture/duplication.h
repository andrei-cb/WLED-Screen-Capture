#pragma once

#include "capture/black_bars.h"
#include "capture/gpu_device.h"
#include "capture/layout.h"
#include "capture/resampler.h"
#include "monitors.h"
#include "util.h"

#include <dxgi1_5.h>

#include <memory>
#include <string>

enum class AcquireResult {
    NewFrame,    // the desktop changed and the downscaled image was updated
    NoChange,    // nothing new on this display
    Unavailable, // duplication is temporarily impossible (secure desktop, mode switch, ...)
    Rebuild,     // device lost or display reconfigured: the whole pipeline must be recreated
};

// Captures one display with DXGI desktop duplication and downscales it on the GPU into a small
// CPU-readable BGRA image (the display's slot size in the final frame).
class DuplicationSource {
public:
    DuplicationSource(std::shared_ptr<GpuDevice> gpu, ComPtr<IDXGIOutput1> output, MonitorInfo monitor);
    ~DuplicationSource();

    DuplicationSource(const DuplicationSource&) = delete;
    DuplicationSource& operator=(const DuplicationSource&) = delete;

    bool configure(int width, int height, std::string& error);

    // Waits up to timeout_ms for a new desktop frame and, when one arrives, renders it into the staging
    // texture. The frame stays acquired until the next call (as recommended for duplication performance).
    AcquireResult acquire(UINT timeout_ms);
    void release_frame();

    bool map(const uint8_t*& data, size_t& pitch);
    void unmap();

    const MonitorInfo& monitor() const { return monitor_; }
    const std::string& problem() const { return problem_; }
    bool has_frame() const { return has_frame_; }
    int width() const { return width_; }
    int height() const { return height_; }

    // Per-display CPU state owned by the capture engine.
    SlotRect slot;
    BlackBarDetector bars;
    Resampler resampler;
    bool fresh = false;

private:
    AcquireResult open();
    AcquireResult on_failure(HRESULT hr, const char* operation);
    bool render(ID3D11Texture2D* desktop);
    void retry_in(std::chrono::milliseconds delay, std::string problem);

    std::shared_ptr<GpuDevice> gpu_;
    ComPtr<IDXGIOutput1> output_;
    ComPtr<IDXGIOutput5> output5_;
    MonitorInfo monitor_;

    ComPtr<IDXGIOutputDuplication> duplication_;
    DXGI_MODE_ROTATION rotation_ = DXGI_MODE_ROTATION_IDENTITY;
    bool legacy_duplication_ = false;
    bool frame_held_ = false;
    bool has_frame_ = false;
    bool mapped_ = false;
    Clock::time_point retry_at_{};
    std::string problem_;

    int width_ = 0;
    int height_ = 0;
    ComPtr<ID3D11Texture2D> target_;
    ComPtr<ID3D11RenderTargetView> target_view_;
    ComPtr<ID3D11Texture2D> staging_;
    ComPtr<ID3D11Buffer> constants_;
    DownscaleParams params_{};

    // Used only when the driver hands out desktop textures that cannot be bound as shader input.
    ComPtr<ID3D11Texture2D> copy_;
    ComPtr<ID3D11ShaderResourceView> copy_view_;
};
