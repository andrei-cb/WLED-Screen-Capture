#include "net/wled_api.h"

#include "net/json_lite.h"
#include "util.h"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <cctype>
#include <charconv>

namespace wled {

namespace {

struct Handle {
    HINTERNET h = nullptr;
    explicit Handle(HINTERNET handle) : h(handle) {}
    ~Handle()
    {
        if (h)
            WinHttpCloseHandle(h);
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    explicit operator bool() const { return h != nullptr; }
};

std::string winhttp_error_text(DWORD code)
{
    switch (code) {
    case ERROR_WINHTTP_TIMEOUT:
        return "Device did not answer (timeout)";
    case ERROR_WINHTTP_CANNOT_CONNECT:
        return "Cannot connect - is the address right and the device online?";
    case ERROR_WINHTTP_NAME_NOT_RESOLVED:
        return "Host not found";
    case ERROR_WINHTTP_CONNECTION_ERROR:
        return "Connection was reset";
    case ERROR_WINHTTP_INVALID_SERVER_RESPONSE:
        return "Invalid reply - is this a WLED device?";
    default:
        return win32_error_text(code);
    }
}

std::optional<std::string> request(const Endpoint& endpoint, const wchar_t* method, const wchar_t* path,
                                   const std::string* body, std::string& error, std::chrono::milliseconds timeout)
{
    Handle session(WinHttpOpen(L"WLEDScreenCap", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME,
                               WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session) {
        error = winhttp_error_text(GetLastError());
        return std::nullopt;
    }
    const int ms = static_cast<int>(timeout.count());
    WinHttpSetTimeouts(session.h, ms, ms, ms, ms);

    const std::wstring host = to_wide(endpoint.host);
    Handle connection(WinHttpConnect(session.h, host.c_str(), static_cast<INTERNET_PORT>(endpoint.http_port), 0));
    if (!connection) {
        error = winhttp_error_text(GetLastError());
        return std::nullopt;
    }
    Handle req(WinHttpOpenRequest(connection.h, method, path, nullptr, WINHTTP_NO_REFERER,
                                  WINHTTP_DEFAULT_ACCEPT_TYPES, 0));
    if (!req) {
        error = winhttp_error_text(GetLastError());
        return std::nullopt;
    }

    const wchar_t* headers = body ? L"Content-Type: application/json\r\n" : WINHTTP_NO_ADDITIONAL_HEADERS;
    const DWORD headers_length = body ? static_cast<DWORD>(-1L) : 0;
    void* data = body ? const_cast<char*>(body->data()) : WINHTTP_NO_REQUEST_DATA;
    const DWORD size = body ? static_cast<DWORD>(body->size()) : 0;
    if (!WinHttpSendRequest(req.h, headers, headers_length, data, size, size, 0) ||
        !WinHttpReceiveResponse(req.h, nullptr)) {
        error = winhttp_error_text(GetLastError());
        return std::nullopt;
    }

    DWORD status = 0;
    DWORD status_size = sizeof status;
    WinHttpQueryHeaders(req.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                        &status, &status_size, WINHTTP_NO_HEADER_INDEX);

    std::string reply;
    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(req.h, &available)) {
            error = winhttp_error_text(GetLastError());
            return std::nullopt;
        }
        if (available == 0)
            break;
        const size_t old_size = reply.size();
        reply.resize(old_size + available);
        DWORD read = 0;
        if (!WinHttpReadData(req.h, reply.data() + old_size, available, &read)) {
            error = winhttp_error_text(GetLastError());
            return std::nullopt;
        }
        reply.resize(old_size + read);
        if (reply.size() > (4u << 20)) {
            error = "Reply is too large";
            return std::nullopt;
        }
    }
    if (status != 200) {
        error = status == 404 ? "Not a WLED device (HTTP 404)" : "HTTP error " + std::to_string(status);
        return std::nullopt;
    }
    return reply;
}

} // namespace

std::optional<Endpoint> parse_host(const std::string& text)
{
    std::string_view s = text;
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
        s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
        s.remove_suffix(1);
    if (s.starts_with("http://"))
        s.remove_prefix(7);
    if (const size_t slash = s.find('/'); slash != std::string_view::npos)
        s = s.substr(0, slash);
    Endpoint endpoint;
    // host:port (not for bare IPv6 literals, which contain several colons)
    if (const size_t colon = s.rfind(':'); colon != std::string_view::npos && s.find(':') == colon) {
        int port = 0;
        const auto port_text = s.substr(colon + 1);
        const auto [ptr, ec] = std::from_chars(port_text.data(), port_text.data() + port_text.size(), port);
        if (ec != std::errc() || ptr != port_text.data() + port_text.size() || port < 1 || port > 65535)
            return std::nullopt;
        endpoint.http_port = port;
        s = s.substr(0, colon);
    }
    if (s.empty())
        return std::nullopt;
    for (const char c : s)
        if (std::isspace(static_cast<unsigned char>(c)))
            return std::nullopt;
    endpoint.host = std::string(s);
    return endpoint;
}

std::optional<DeviceInfo> parse_info(const std::string& body)
{
    const auto doc = json::parse(body);
    if (!doc || !doc->is_object())
        return std::nullopt;
    const json::Value& leds = (*doc)["leds"];
    if (!leds.is_object())
        return std::nullopt;
    DeviceInfo info;
    info.name = (*doc)["name"].to_string("WLED");
    info.version = (*doc)["ver"].to_string();
    info.arch = (*doc)["arch"].to_string();
    info.led_count = leds["count"].to_int(0);
    info.rgbw = leds["rgbw"].to_bool(false);
    info.live = (*doc)["live"].to_bool(false);
    return info;
}

std::optional<DeviceInfo> get_info(const Endpoint& endpoint, std::string& error, std::chrono::milliseconds timeout)
{
    const auto body = request(endpoint, L"GET", L"/json/info", nullptr, error, timeout);
    if (!body)
        return std::nullopt;
    auto info = parse_info(*body);
    if (!info)
        error = "Unexpected reply - is this a WLED device?";
    return info;
}

std::optional<DeviceState> get_state(const Endpoint& endpoint, std::string& error, std::chrono::milliseconds timeout)
{
    const auto body = request(endpoint, L"GET", L"/json/state", nullptr, error, timeout);
    if (!body)
        return std::nullopt;
    const auto doc = json::parse(*body);
    if (!doc || !doc->is_object()) {
        error = "Unexpected reply - is this a WLED device?";
        return std::nullopt;
    }
    return DeviceState{(*doc)["on"].to_bool(false), (*doc)["bri"].to_int(255)};
}

bool set_state(const Endpoint& endpoint, const std::string& json_body, std::string& error,
               std::chrono::milliseconds timeout)
{
    return request(endpoint, L"POST", L"/json/state", &json_body, error, timeout).has_value();
}

} // namespace wled
