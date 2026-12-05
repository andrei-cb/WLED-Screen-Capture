#include "capture/capture_engine.h"

#include "log.h"
#include "net/hyperion_proto.h"

#include <avrt.h>
#include <dxgi1_2.h>

#include <algorithm>
#include <cstring>
#include <format>

using namespace std::chrono_literals;

namespace {

constexpr auto kPreviewInterval = 33ms; // the preview never needs more than ~30 fps
constexpr int kMessageDuration = -1;    // keep the image until we send another one or disconnect

} // namespace

CaptureEngine::CaptureEngine(FrameExchange& exchange, PreviewSink& preview) : exchange_(exchange), preview_(preview)
{
    stop_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    timer_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!timer_) // high resolution timers need Windows 10 1803+
        timer_ = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
}

CaptureEngine::~CaptureEngine()
{
    stop();
    if (timer_)
        CloseHandle(timer_);
    if (stop_event_)
        CloseHandle(stop_event_);
}

void CaptureEngine::start(const CaptureConfig& config)
{
    stop();
    config_ = config;
    config_.max_fps = std::clamp(config_.max_fps, 1, 240);
    stop_ = false;
    rebuild_requested_ = false;
    ResetEvent(stop_event_);
    set_status(CaptureState::Starting, "Starting");
    thread_ = std::thread([this] { run(); });
}

void CaptureEngine::stop()
{
    if (!thread_.joinable())
        return;
    stop_ = true;
    SetEvent(stop_event_);
    thread_.join();
}

CaptureStatus CaptureEngine::status() const
{
    std::lock_guard lock(status_mutex_);
    return status_;
}

void CaptureEngine::set_status(CaptureState state, std::string message)
{
    std::lock_guard lock(status_mutex_);
    if (status_.state != state || status_.message != message) {
        if (!message.empty() && (state == CaptureState::Error || state == CaptureState::Waiting))
            hlog::warn("Capture: {}", message);
    }
    status_.state = state;
    status_.message = std::move(message);
    status_.width = layout_.width;
    status_.height = layout_.height;
    status_.displays = static_cast<int>(sources_.size());
    status_.frames = frames_;
    status_.frame_ms = frame_ms_;
}

void CaptureEngine::wait_until(Clock::time_point deadline)
{
    const auto remaining = deadline - Clock::now();
    if (remaining <= Clock::duration::zero())
        return;
    if (timer_) {
        LARGE_INTEGER due;
        due.QuadPart = -std::max<long long>(1, std::chrono::duration_cast<std::chrono::nanoseconds>(remaining).count() / 100);
        if (SetWaitableTimerEx(timer_, &due, 0, nullptr, nullptr, nullptr, 0)) {
            const HANDLE handles[] = {stop_event_, timer_};
            WaitForMultipleObjects(2, handles, FALSE, INFINITE);
            return;
        }
    }
    WaitForSingleObject(stop_event_,
                        static_cast<DWORD>(std::chrono::ceil<std::chrono::milliseconds>(remaining).count()));
}

void CaptureEngine::teardown()
{
    sources_.clear();
    gpus_.clear();
}

bool CaptureEngine::rebuild()
{
    teardown();
    set_status(CaptureState::Starting, "Starting");

    // Re-enumerate every time: indices, resolutions and even adapters change when displays are
    // re-plugged, rotated, or the GPU driver restarts.
    std::vector<MonitorInfo> selected;
    for (auto& monitor : enumerate_monitors())
        if (std::find(config_.monitor_ids.begin(), config_.monitor_ids.end(), monitor.id) != config_.monitor_ids.end())
            selected.push_back(std::move(monitor));
    if (selected.empty()) {
        layout_ = {};
        set_status(CaptureState::Waiting, config_.monitor_ids.empty() ? "No display selected"
                                                                      : "Selected displays are not connected");
        return false;
    }

    ComPtr<IDXGIFactory1> factory;
    if (HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory)); FAILED(hr)) {
        set_status(CaptureState::Error, "DXGI is unavailable: " + hresult_text(hr));
        return false;
    }

    std::vector<std::unique_ptr<DuplicationSource>> sources(selected.size());
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT a = 0; factory->EnumAdapters1(a, &adapter) != DXGI_ERROR_NOT_FOUND; ++a) {
        ComPtr<IDXGIOutput> output;
        for (UINT o = 0; adapter->EnumOutputs(o, &output) != DXGI_ERROR_NOT_FOUND; ++o) {
            DXGI_OUTPUT_DESC desc{};
            output->GetDesc(&desc);
            const auto it = std::find_if(selected.begin(), selected.end(),
                                         [&](const MonitorInfo& m) { return m.device_name == desc.DeviceName; });
            if (it == selected.end() || sources[static_cast<size_t>(it - selected.begin())])
                continue;

            DXGI_ADAPTER_DESC1 adapter_desc{};
            adapter->GetDesc1(&adapter_desc);
            std::shared_ptr<GpuDevice> gpu;
            for (const auto& existing : gpus_)
                if (existing->luid.LowPart == adapter_desc.AdapterLuid.LowPart &&
                    existing->luid.HighPart == adapter_desc.AdapterLuid.HighPart)
                    gpu = existing;
            if (!gpu) {
                std::string error;
                gpu = GpuDevice::create(adapter.Get(), error);
                if (!gpu) {
                    set_status(CaptureState::Error, error);
                    return false;
                }
                gpus_.push_back(gpu);
            }

            ComPtr<IDXGIOutput1> output1;
            if (FAILED(output.As(&output1))) {
                set_status(CaptureState::Error, "Desktop duplication requires Windows 8 or newer");
                return false;
            }
            sources[static_cast<size_t>(it - selected.begin())] =
                std::make_unique<DuplicationSource>(gpu, output1, *it);
        }
    }
    for (auto& source : sources)
        if (source)
            sources_.push_back(std::move(source));
    if (sources_.empty()) {
        set_status(CaptureState::Waiting, "Selected displays are not connected");
        return false;
    }

    std::vector<RECT> rects;
    for (const auto& source : sources_)
        rects.push_back(source->monitor().bounds);
    layout_ = compute_layout(rects, config_.layout, config_.downscale);
    for (size_t i = 0; i < sources_.size(); ++i) {
        auto& source = *sources_[i];
        source.slot = layout_.slots[i];
        std::string error;
        if (!source.configure(source.slot.w, source.slot.h, error)) {
            set_status(CaptureState::Error, error);
            return false;
        }
    }

    composite_.assign(static_cast<size_t>(layout_.width) * layout_.height * 3, 0);
    ++layout_id_;
    std::string names;
    for (const auto& source : sources_)
        names += (names.empty() ? "" : ", ") + source->monitor().name;
    hlog::info("Capturing {} -> {}x{} @ {} fps max", names, layout_.width, layout_.height, config_.max_fps);
    return true;
}

void CaptureEngine::run()
{
    SetThreadDescription(GetCurrentThread(), L"Capture");
    // MMCSS keeps the capture thread responsive while games or encoders load the CPU.
    DWORD task_index = 0;
    HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Capture", &task_index);
    if (!mmcss)
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);

    const auto interval =
        std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / config_.max_fps));
    const UINT wait_ms = static_cast<UINT>(
        std::max<long long>(1, std::chrono::duration_cast<std::chrono::milliseconds>(interval).count()));

    frames_ = 0;
    frame_ms_ = 0.0;
    bool ready = false;
    Clock::time_point retry_at{};

    while (!stop_) {
        if (rebuild_requested_.exchange(false)) {
            ready = false;
            retry_at = {};
        }
        if (!ready) {
            if (Clock::now() < retry_at) {
                wait_until(std::min(retry_at, Clock::now() + 250ms));
                continue;
            }
            ready = rebuild();
            if (!ready) {
                teardown();
                retry_at = Clock::now() + 1s;
                continue;
            }
        }

        const auto frame_start = Clock::now();

        // Block on the first display (frame pacing follows its updates), then poll the others.
        bool rebuild_needed = false;
        for (size_t i = 0; i < sources_.size() && !rebuild_needed; ++i) {
            const AcquireResult result = sources_[i]->acquire(i == 0 ? wait_ms : 0);
            sources_[i]->fresh = result == AcquireResult::NewFrame;
            rebuild_needed = result == AcquireResult::Rebuild;
        }
        if (rebuild_needed) {
            hlog::info("Display configuration changed, rebuilding the capture pipeline");
            teardown();
            ready = false;
            retry_at = Clock::now() + 250ms;
            continue;
        }

        process_and_publish(Clock::now());

        int unavailable = 0;
        std::string problem;
        for (const auto& source : sources_) {
            if (!source->problem().empty()) {
                ++unavailable;
                if (problem.empty())
                    problem = sources_.size() > 1 ? source->monitor().name + ": " + source->problem()
                                                  : source->problem();
            }
        }
        set_status(unavailable == static_cast<int>(sources_.size()) ? CaptureState::Waiting : CaptureState::Running,
                   std::move(problem));

        wait_until(frame_start + interval);
    }

    teardown();
    if (mmcss)
        AvRevertMmThreadCharacteristics(mmcss);
    layout_ = {};
    set_status(CaptureState::Stopped, "");
}

void CaptureEngine::process_and_publish(Clock::time_point now)
{
    bool dirty = false;
    for (auto& source_ptr : sources_) {
        DuplicationSource& source = *source_ptr;
        if (!source.has_frame())
            continue;
        const bool reevaluate = config_.black_bars && source.bars.pending();
        if (!source.fresh && !reevaluate)
            continue;

        const uint8_t* pixels = nullptr;
        size_t pitch = 0;
        if (!source.map(pixels, pitch))
            continue;

        const bool crop_changed = config_.black_bars && source.bars.update(pixels, pitch, now);
        if (source.fresh || crop_changed) {
            const CropRect crop =
                config_.black_bars ? source.bars.crop() : CropRect{0, 0, source.width(), source.height()};
            const SlotRect& slot = source.slot;
            const size_t stride = static_cast<size_t>(layout_.width) * 3;
            source.resampler.run(pixels + static_cast<size_t>(crop.y) * pitch + static_cast<size_t>(crop.x) * 4,
                                 pitch, crop.w, crop.h,
                                 composite_.data() + static_cast<size_t>(slot.y) * stride +
                                     static_cast<size_t>(slot.x) * 3,
                                 stride, slot.w, slot.h);
            dirty = true;
        }
        source.unmap();
    }

    if (dirty) {
        publish();
        const double ms = std::chrono::duration<double, std::milli>(Clock::now() - now).count();
        frame_ms_ = frames_ == 0 ? ms : frame_ms_ * 0.9 + ms * 0.1;
        ++frames_;
        preview_dirty_ = true;
    }
    if (preview_requested_.exchange(false))
        preview_dirty_ = true;
    if (preview_dirty_ && preview_.active() && Clock::now() - last_preview_ >= kPreviewInterval)
        send_preview(Clock::now());
    else if (!preview_.active())
        preview_dirty_ = false;
}

void CaptureEngine::publish()
{
    FrameBuffer& frame = exchange_.back();
    if (frame.layout_id != layout_id_) {
        frame.pixel_offset = proto::prepare_image_message(frame.message, layout_.width, layout_.height,
                                                          kMessageDuration);
        frame.width = layout_.width;
        frame.height = layout_.height;
        frame.layout_id = layout_id_;
    }
    std::memcpy(frame.pixels(), composite_.data(), composite_.size());
    frame.seq = ++seq_;
    exchange_.publish();
}

void CaptureEngine::send_preview(Clock::time_point now)
{
    if (composite_.empty())
        return;
    preview_.submit(composite_.data(), layout_.width, layout_.height);
    last_preview_ = now;
    preview_dirty_ = false;
}
