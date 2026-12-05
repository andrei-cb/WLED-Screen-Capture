#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

// One encoded frame: a complete, size-prefixed FlatBuffers image request. The capture thread writes
// pixels straight into the message, so sending needs no extra copy or encoding step.
struct FrameBuffer {
    std::vector<uint8_t> message;
    size_t pixel_offset = 0;
    int width = 0;
    int height = 0;
    uint64_t layout_id = 0; // which capture layout the header was written for
    uint64_t seq = 0;       // 0 = never written

    uint8_t* pixels() { return message.data() + pixel_offset; }
};

// Triple buffer between the capture thread (producer) and the network thread (consumer). The producer
// never waits and the consumer always gets the newest frame: when the network is slower than the
// capture, old frames are dropped instead of queued, which keeps latency minimal.
class FrameExchange {
public:
    FrameExchange()
    {
        for (auto& slot : slots_)
            slot = std::make_unique<FrameBuffer>();
    }

    // Producer only.
    FrameBuffer& back() { return *slots_[back_]; }

    void publish()
    {
        {
            std::lock_guard lock(mutex_);
            std::swap(back_, ready_);
            fresh_ = true;
        }
        cv_.notify_one();
    }

    // Consumer only: waits for a frame newer than the last one taken. Returns nullptr on timeout/abort.
    FrameBuffer* take(std::chrono::milliseconds timeout, const std::atomic<bool>& abort)
    {
        std::unique_lock lock(mutex_);
        cv_.wait_for(lock, timeout, [&] { return fresh_ || abort.load(); });
        if (!fresh_)
            return nullptr;
        std::swap(front_, ready_);
        fresh_ = false;
        return slots_[front_].get();
    }

    // Consumer only: the frame taken last, if any.
    FrameBuffer* current()
    {
        FrameBuffer* frame = slots_[front_].get();
        return frame->seq ? frame : nullptr;
    }

    void wake()
    {
        std::lock_guard lock(mutex_);
        cv_.notify_all();
    }

private:
    std::mutex mutex_;
    std::condition_variable cv_;
    std::array<std::unique_ptr<FrameBuffer>, 3> slots_;
    int back_ = 0;
    int ready_ = 1;
    int front_ = 2;
    bool fresh_ = false;
};

// Hands frames to the UI for the preview. Inactive (no copies at all) while the window is hidden,
// minimized or the preview is turned off. Frames are coalesced: at most one UI wake-up is pending.
class PreviewSink {
public:
    explicit PreviewSink(std::function<void()> notify) : notify_(std::move(notify)) {}

    void set_active(bool active) { active_ = active; }
    bool active() const { return active_; }

    void submit(const uint8_t* rgb, int width, int height)
    {
        if (!active_)
            return;
        {
            std::lock_guard lock(mutex_);
            pixels_.assign(rgb, rgb + static_cast<size_t>(width) * height * 3);
            width_ = width;
            height_ = height;
            has_frame_ = true;
        }
        if (!pending_.exchange(true))
            notify_();
    }

    // UI thread.
    bool take(std::vector<uint8_t>& out, int& width, int& height)
    {
        std::lock_guard lock(mutex_);
        pending_ = false;
        if (!has_frame_)
            return false;
        out.swap(pixels_);
        width = width_;
        height = height_;
        has_frame_ = false;
        return true;
    }

private:
    std::function<void()> notify_;
    std::atomic<bool> active_{false};
    std::atomic<bool> pending_{false};
    std::mutex mutex_;
    std::vector<uint8_t> pixels_;
    int width_ = 0;
    int height_ = 0;
    bool has_frame_ = false;
};
