#pragma once

#include "frame_exchange.h"
#include "util.h"

#include <winsock2.h>

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct ServerConfig {
    std::string host;
    int port = 19400;
    int priority = 150;

    bool operator==(const ServerConfig&) const = default;
};

enum class NetState { Stopped, Connecting, Connected, Error };

struct NetStatus {
    NetState state = NetState::Stopped;
    std::string message;
    uint64_t bytes_sent = 0;
    uint64_t frames_sent = 0;
};

// Streams frames to Hyperion's FlatBuffers server on its own thread so a slow or unreachable server
// never stalls capturing. Reconnects automatically with back-off and always sends the newest frame.
class HyperionClient {
public:
    explicit HyperionClient(FrameExchange& exchange);
    ~HyperionClient();

    void start(const ServerConfig& config);
    void stop(); // clears our priority on the server before disconnecting
    bool running() const { return thread_.joinable(); }

    NetStatus status() const;

private:
    void run();
    bool connect_socket(std::string& error);
    void close_socket(bool clear_priority);
    bool send_all(const uint8_t* data, size_t size, std::string& error);
    bool pump_replies(std::string& error);
    void wait_for(std::chrono::milliseconds delay);
    void set_state(NetState state, std::string message);

    FrameExchange& exchange_;
    ServerConfig config_;
    std::thread thread_;
    std::atomic<bool> stop_{false};
    SOCKET socket_ = INVALID_SOCKET;
    std::vector<uint8_t> inbox_;
    std::string server_error_;

    std::atomic<uint64_t> bytes_sent_{0};
    std::atomic<uint64_t> frames_sent_{0};
    mutable std::mutex status_mutex_;
    NetState state_ = NetState::Stopped;
    std::string message_;
};
