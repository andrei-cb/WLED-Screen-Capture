#include "net/wled_client.h"

#include "log.h"
#include "net/ddp.h"

#include <ws2tcpip.h>

#include <algorithm>
#include <cstring>
#include <format>

using namespace std::chrono_literals;

namespace {

constexpr auto kKeepAliveInterval = 1s;  // WLED leaves realtime mode after ~2.5 s without data
constexpr auto kMonitorInterval = 3s;
constexpr auto kHttpTimeout = 1500ms;

} // namespace

WledClient::WledClient(FrameExchange& exchange) : exchange_(exchange) {}

WledClient::~WledClient()
{
    stop();
}

void WledClient::start(const WledConfig& config, std::shared_ptr<const LedPipelineConfig> pipeline)
{
    stop();
    config_ = config;
    stop_ = false;
    bytes_sent_ = 0;
    frames_sent_ = 0;
    led_count_ = 0;
    reachable_ = false;
    reapply_state_ = false;
    original_state_.reset();
    pipeline_.reset();
    set_pipeline(std::move(pipeline));
    set_state(NetState::Connecting, "Connecting to " + config_.host);
    thread_ = std::thread([this] { run(); });
}

void WledClient::stop()
{
    if (!thread_.joinable())
        return;
    stop_ = true;
    exchange_.wake();
    wake_.notify_all();
    thread_.join();
    set_state(NetState::Stopped, "Not connected");
}

void WledClient::set_pipeline(std::shared_ptr<const LedPipelineConfig> pipeline)
{
    {
        std::lock_guard lock(pipeline_mutex_);
        pending_pipeline_ = std::move(pipeline);
    }
    pipeline_changed_ = true;
    exchange_.wake();
}

NetStatus WledClient::status() const
{
    std::lock_guard lock(status_mutex_);
    return {state_, message_, bytes_sent_.load(), frames_sent_.load()};
}

bool WledClient::take_colors(std::vector<Rgb>& out)
{
    std::lock_guard lock(colors_mutex_);
    if (!colors_fresh_)
        return false;
    out = preview_colors_;
    colors_fresh_ = false;
    return true;
}

void WledClient::set_state(NetState state, std::string message)
{
    std::lock_guard lock(status_mutex_);
    state_ = state;
    message_ = std::move(message);
}

void WledClient::connected_message()
{
    set_state(NetState::Connected, std::format("{} · {} LEDs · DDP", config_.host, led_count_.load()));
}

bool WledClient::open_socket(const std::string& host, std::string& error)
{
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_DGRAM;
    hints.ai_protocol = IPPROTO_UDP;
    addrinfo* results = nullptr;
    const std::string port = std::to_string(ddp::kPort);
    if (getaddrinfo(host.c_str(), port.c_str(), &hints, &results) != 0) {
        error = "Host not found: " + host;
        return false;
    }
    for (addrinfo* ai = results; ai; ai = ai->ai_next) {
        SOCKET s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s == INVALID_SOCKET)
            continue;
        // A connected UDP socket only needs send() and reports ICMP errors.
        if (connect(s, ai->ai_addr, static_cast<int>(ai->ai_addrlen)) == 0) {
            socket_ = s;
            break;
        }
        closesocket(s);
    }
    freeaddrinfo(results);
    if (socket_ == INVALID_SOCKET)
        error = "Cannot open a UDP socket to " + host;
    return socket_ != INVALID_SOCKET;
}

void WledClient::close_socket()
{
    if (socket_ != INVALID_SOCKET) {
        closesocket(socket_);
        socket_ = INVALID_SOCKET;
    }
}

bool WledClient::apply_device_state(std::string& error)
{
    std::string body = R"({"on":true)";
    if (config_.max_brightness)
        body += R"(,"bri":255)";
    body += "}";
    return wled::set_state(endpoint_, body, error, kHttpTimeout);
}

void WledClient::restore_device_state()
{
    if (!reachable_)
        return;
    // Ending realtime mode right away lets WLED resume its own effect instead of waiting for its timeout.
    std::string body = R"({"live":false)";
    if (original_state_) {
        body += std::format(R"(,"on":{})", original_state_->on ? "true" : "false");
        if (config_.max_brightness)
            body += std::format(R"(,"bri":{})", original_state_->brightness);
    }
    body += "}";
    std::string error;
    if (!wled::set_state(endpoint_, body, error, kHttpTimeout))
        hlog::warn("WLED: could not restore the device state: {}", error);
}

void WledClient::render(const FrameBuffer& frame)
{
    if (pipeline_changed_.exchange(false)) {
        std::lock_guard lock(pipeline_mutex_);
        pipeline_ = pending_pipeline_;
        if (pipeline_) {
            mapper_.configure(pipeline_->leds, pipeline_->mapping, pipeline_->reduced_pixels, pipeline_->accuracy);
            calibration_.configure(pipeline_->profiles, static_cast<int>(pipeline_->leds.size()));
        }
    }
    if (!pipeline_) {
        colors_.clear();
    } else if (frame.width > 0 && frame.height > 0 &&
               frame.message.size() >= frame.pixel_offset + static_cast<size_t>(frame.width) * frame.height * 3) {
        mapper_.process(frame.message.data() + frame.pixel_offset, frame.width, frame.height, colors_);
        calibration_.apply(colors_);
    }

    // The device's LED count decides the output size: extra layout LEDs are dropped, missing ones are black.
    const int device = led_count_;
    const size_t count = device > 0 ? static_cast<size_t>(device) : colors_.size();
    output_.assign(count * 3, 0);
    const size_t copy = std::min(count, colors_.size());
    for (size_t i = 0; i < copy; ++i) {
        output_[i * 3] = colors_[i].r;
        output_[i * 3 + 1] = colors_[i].g;
        output_[i * 3 + 2] = colors_[i].b;
    }

    std::lock_guard lock(colors_mutex_);
    preview_colors_ = colors_;
    colors_fresh_ = true;
}

bool WledClient::send_frame(std::string& error)
{
    if (output_.empty())
        return true;
    bool ok = true;
    ddp::build_packets(output_.data(), output_.size(), sequence_, packet_, [&](const uint8_t* data, size_t size) {
        if (!ok)
            return;
        const int sent = send(socket_, reinterpret_cast<const char*>(data), static_cast<int>(size), 0);
        if (sent == SOCKET_ERROR) {
            const int code = WSAGetLastError();
            // ICMP "port unreachable" from an earlier packet; UDP keeps working once the device is back.
            if (code != WSAECONNRESET) {
                error = win32_error_text(static_cast<unsigned long>(code));
                ok = false;
            }
            return;
        }
        bytes_sent_ += static_cast<uint64_t>(sent);
    });
    if (ok)
        ++frames_sent_;
    return ok;
}

void WledClient::monitor()
{
    SetThreadDescription(GetCurrentThread(), L"WLED monitor");
    std::unique_lock lock(wake_mutex_);
    while (!stop_) {
        wake_.wait_for(lock, kMonitorInterval, [this] { return stop_.load(); });
        if (stop_)
            break;
        lock.unlock();
        std::string error;
        const auto info = wled::get_info(endpoint_, error, kHttpTimeout);
        lock.lock();
        if (stop_)
            break;
        if (info) {
            {
                std::lock_guard info_lock(info_mutex_);
                info_ = *info;
            }
            if (info->led_count != led_count_) {
                hlog::info("WLED: LED count changed to {}", info->led_count);
                led_count_ = info->led_count;
            }
            if (!reachable_) {
                hlog::info("WLED {} is reachable again", config_.host);
                reachable_ = true;
                reapply_state_ = true; // the device may have rebooted
            }
            connected_message();
        } else if (reachable_ || status().state != NetState::Error) {
            hlog::warn("WLED {} is not reachable: {}", config_.host, error);
            reachable_ = false;
            set_state(NetState::Error, error);
        }
    }
}

void WledClient::run()
{
    SetThreadDescription(GetCurrentThread(), L"WLED client");

    const auto endpoint = wled::parse_host(config_.host);
    if (!endpoint) {
        set_state(NetState::Error, "Enter the WLED device address");
        std::unique_lock lock(wake_mutex_);
        wake_.wait(lock, [this] { return stop_.load(); });
        return;
    }
    endpoint_ = *endpoint;

    // Wait until the device answers: we need its LED count and current state.
    auto backoff = 500ms;
    while (!stop_) {
        std::string error;
        const auto info = wled::get_info(endpoint_, error, kHttpTimeout);
        if (info) {
            {
                std::lock_guard lock(info_mutex_);
                info_ = *info;
            }
            led_count_ = info->led_count;
            original_state_ = wled::get_state(endpoint_, error, kHttpTimeout);
            if (open_socket(endpoint_.host, error) && apply_device_state(error)) {
                reachable_ = true;
                hlog::info("Streaming to WLED '{}' {} at {} ({} LEDs{})", info->name, info->version, config_.host,
                           info->led_count, info->rgbw ? ", RGBW" : "");
                connected_message();
                break;
            }
            close_socket();
        }
        if (stop_)
            break;
        set_state(NetState::Error, error);
        std::unique_lock lock(wake_mutex_);
        wake_.wait_for(lock, backoff, [this] { return stop_.load(); });
        backoff = std::min<std::chrono::milliseconds>(backoff * 2, 5s);
    }
    if (stop_) {
        close_socket();
        return;
    }

    monitor_thread_ = std::thread([this] { monitor(); });

    auto last_send = Clock::now();
    bool have_output = false;
    while (!stop_) {
        FrameBuffer* frame = exchange_.take(250ms, stop_);
        if (stop_)
            break;
        if (!frame && pipeline_changed_)
            frame = exchange_.current(); // layout or calibration edited while the screen is static

        if (reapply_state_.exchange(false)) {
            std::string error;
            if (!apply_device_state(error))
                hlog::warn("WLED: {}", error);
        }

        const auto now = Clock::now();
        bool send = false;
        if (frame) {
            render(*frame);
            have_output = true;
            send = true;
        } else if (have_output && now - last_send >= kKeepAliveInterval) {
            FrameBuffer* current = exchange_.current();
            if (current && led_count_ > 0 && output_.size() != static_cast<size_t>(led_count_) * 3)
                render(*current); // the device's LED count changed
            send = true;
        }
        if (send) {
            std::string error;
            if (!send_frame(error)) {
                set_state(NetState::Error, error);
            } else if (reachable_ && status().state != NetState::Connected) {
                connected_message();
            }
            last_send = now;
        }
    }

    wake_.notify_all();
    if (monitor_thread_.joinable())
        monitor_thread_.join();
    restore_device_state();
    close_socket();
}
