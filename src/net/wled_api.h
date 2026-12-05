#pragma once

#include <chrono>
#include <optional>
#include <string>

// Blocking calls to WLED's JSON API (http://<host>/json/...). Used from worker threads only.
namespace wled {

struct DeviceInfo {
    std::string name;
    std::string version;
    std::string arch;
    int led_count = 0;
    bool rgbw = false;
    bool live = false; // currently showing realtime data
};

struct DeviceState {
    bool on = false;
    int brightness = 255;
};

// Accepts "192.168.1.5", "wled.local", "http://192.168.1.5/" or "host:port" (HTTP port).
struct Endpoint {
    std::string host;
    int http_port = 80;
};
std::optional<Endpoint> parse_host(const std::string& text);

std::optional<DeviceInfo> get_info(const Endpoint& endpoint, std::string& error,
                                   std::chrono::milliseconds timeout = std::chrono::milliseconds(2500));
std::optional<DeviceState> get_state(const Endpoint& endpoint, std::string& error,
                                     std::chrono::milliseconds timeout = std::chrono::milliseconds(2500));
// POSTs a JSON body to /json/state.
bool set_state(const Endpoint& endpoint, const std::string& json_body, std::string& error,
               std::chrono::milliseconds timeout = std::chrono::milliseconds(2500));

// Parses a /json/info reply (exposed for tests).
std::optional<DeviceInfo> parse_info(const std::string& body);

} // namespace wled
