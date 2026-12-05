#include "net/hyperion_client.h"

#include "log.h"
#include "net/hyperion_proto.h"

#include <ws2tcpip.h>

#include <algorithm>
#include <format>

using namespace std::chrono_literals;

namespace {

constexpr auto kConnectTimeout = 3s;
constexpr auto kKeepAliveInterval = 1s; // resend the last frame when the screen is static
constexpr DWORD kSendTimeoutMs = 3000;
constexpr uint32_t kMaxReplySize = 1 << 20;
constexpr const char* kOrigin = "WLEDScreenCap";

std::string socket_error_text(int code)
{
    switch (code) {
    case WSAECONNREFUSED:
        return "Connection refused - is the Flatbuffers server enabled in Hyperion?";
    case WSAETIMEDOUT:
        return "Connection timed out";
    case WSAEHOSTUNREACH:
    case WSAENETUNREACH:
        return "Host is unreachable";
    case WSAECONNRESET:
    case WSAECONNABORTED:
        return "Connection was closed by the server";
    case WSAHOST_NOT_FOUND:
    case WSANO_DATA:
        return "Host not found";
    default:
        return win32_error_text(static_cast<unsigned long>(code));
    }
}

} // namespace

HyperionClient::HyperionClient(FrameExchange& exchange) : exchange_(exchange) {}

HyperionClient::~HyperionClient()
{
    stop();
}

void HyperionClient::start(const ServerConfig& config)
{
    stop();
    config_ = config;
    stop_ = false;
    bytes_sent_ = 0;
    frames_sent_ = 0;
    set_state(NetState::Connecting, std::format("Connecting to {}:{}", config_.host, config_.port));
    thread_ = std::thread([this] { run(); });
}

void HyperionClient::stop()
{
    if (!thread_.joinable())
        return;
    stop_ = true;
    exchange_.wake();
    thread_.join();
    set_state(NetState::Stopped, "Not connected");
}

NetStatus HyperionClient::status() const
{
    std::lock_guard lock(status_mutex_);
    return {state_, message_, bytes_sent_.load(), frames_sent_.load()};
}

void HyperionClient::set_state(NetState state, std::string message)
{
    std::lock_guard lock(status_mutex_);
    state_ = state;
    message_ = std::move(message);
}

void HyperionClient::wait_for(std::chrono::milliseconds delay)
{
    const auto until = Clock::now() + delay;
    while (!stop_ && Clock::now() < until)
        std::this_thread::sleep_for(std::min<Clock::duration>(50ms, until - Clock::now()));
}

bool HyperionClient::connect_socket(std::string& error)
{
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    addrinfo* results = nullptr;
    const std::string port = std::to_string(config_.port);
    if (const int rc = getaddrinfo(config_.host.c_str(), port.c_str(), &hints, &results); rc != 0) {
        error = std::format("Cannot resolve {}: {}", config_.host, socket_error_text(rc));
        return false;
    }

    error = "Connection failed";
    for (addrinfo* ai = results; ai && !stop_; ai = ai->ai_next) {
        SOCKET s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s == INVALID_SOCKET)
            continue;

        // Non-blocking connect so the attempt can time out quickly and be cancelled by stop().
        u_long non_blocking = 1;
        ioctlsocket(s, FIONBIO, &non_blocking);
        int rc = connect(s, ai->ai_addr, static_cast<int>(ai->ai_addrlen));
        int code = rc == 0 ? 0 : WSAGetLastError();
        if (code == WSAEWOULDBLOCK) {
            code = WSAETIMEDOUT;
            const auto deadline = Clock::now() + kConnectTimeout;
            while (!stop_ && Clock::now() < deadline) {
                fd_set writable, failed;
                FD_ZERO(&writable);
                FD_ZERO(&failed);
                FD_SET(s, &writable);
                FD_SET(s, &failed);
                timeval tv{0, 100'000};
                rc = select(0, nullptr, &writable, &failed, &tv);
                if (rc > 0) {
                    int so_error = 0;
                    int len = sizeof so_error;
                    getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&so_error), &len);
                    code = FD_ISSET(s, &failed) && so_error == 0 ? WSAECONNREFUSED : so_error;
                    break;
                }
                if (rc < 0) {
                    code = WSAGetLastError();
                    break;
                }
            }
        }
        if (code != 0) {
            error = socket_error_text(code);
            closesocket(s);
            continue;
        }

        non_blocking = 0;
        ioctlsocket(s, FIONBIO, &non_blocking);
        BOOL no_delay = TRUE;
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&no_delay), sizeof no_delay);
        DWORD timeout = kSendTimeoutMs;
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof timeout);
        socket_ = s;
        break;
    }
    freeaddrinfo(results);
    return socket_ != INVALID_SOCKET;
}

void HyperionClient::close_socket(bool clear_priority)
{
    if (socket_ == INVALID_SOCKET)
        return;
    if (clear_priority) {
        // Lets Hyperion fall back to the next source right away instead of waiting for the timeout.
        const auto clear = proto::clear_message(config_.priority);
        std::string ignored;
        send_all(clear.data(), clear.size(), ignored);
        shutdown(socket_, SD_SEND);
    }
    closesocket(socket_);
    socket_ = INVALID_SOCKET;
    inbox_.clear();
}

bool HyperionClient::send_all(const uint8_t* data, size_t size, std::string& error)
{
    while (size > 0) {
        const int chunk = static_cast<int>(std::min<size_t>(size, 1 << 30));
        const int sent = send(socket_, reinterpret_cast<const char*>(data), chunk, 0);
        if (sent == SOCKET_ERROR) {
            const int code = WSAGetLastError();
            error = code == WSAETIMEDOUT ? "Server stopped accepting data" : socket_error_text(code);
            return false;
        }
        data += sent;
        size -= static_cast<size_t>(sent);
        bytes_sent_ += static_cast<uint64_t>(sent);
    }
    return true;
}

bool HyperionClient::pump_replies(std::string& error)
{
    // Hyperion answers every request. Those replies must be drained or the server ends up blocked on
    // a full socket buffer; they also carry the error messages we show to the user.
    for (;;) {
        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(socket_, &readable);
        timeval tv{0, 0};
        const int rc = select(0, &readable, nullptr, nullptr, &tv);
        if (rc == 0)
            break;
        if (rc < 0) {
            error = socket_error_text(WSAGetLastError());
            return false;
        }
        char buffer[16 * 1024];
        const int received = recv(socket_, buffer, sizeof buffer, 0);
        if (received == 0) {
            error = server_error_.empty() ? "Server closed the connection" : server_error_;
            return false;
        }
        if (received < 0) {
            error = socket_error_text(WSAGetLastError());
            return false;
        }
        inbox_.insert(inbox_.end(), buffer, buffer + received);
    }

    size_t offset = 0;
    while (inbox_.size() - offset >= 4) {
        const uint8_t* p = inbox_.data() + offset;
        const uint32_t length = (uint32_t{p[0]} << 24) | (uint32_t{p[1]} << 16) | (uint32_t{p[2]} << 8) | p[3];
        if (length > kMaxReplySize) {
            error = "Unexpected data from server (is this the Flatbuffers port?)";
            return false;
        }
        if (inbox_.size() - offset < 4 + length)
            break;
        proto::Reply reply;
        if (proto::parse_reply(p + 4, length, reply) && !reply.error.empty() && reply.error != server_error_) {
            server_error_ = reply.error;
            hlog::warn("Hyperion: {}", reply.error);
            set_state(NetState::Error, "Hyperion: " + reply.error);
        }
        offset += 4 + length;
    }
    inbox_.erase(inbox_.begin(), inbox_.begin() + static_cast<ptrdiff_t>(offset));
    return true;
}

void HyperionClient::run()
{
    SetThreadDescription(GetCurrentThread(), L"Hyperion client");
    const std::string endpoint = std::format("{}:{}", config_.host, config_.port);
    auto backoff = 500ms;
    bool resend = false;
    auto last_send = Clock::now();

    while (!stop_) {
        std::string error;
        if (socket_ == INVALID_SOCKET) {
            set_state(NetState::Connecting, "Connecting to " + endpoint);
            if (!connect_socket(error)) {
                if (stop_)
                    break;
                set_state(NetState::Error, error);
                wait_for(backoff);
                backoff = std::min<std::chrono::milliseconds>(backoff * 2, 5s);
                continue;
            }
            const auto registration = proto::register_message(kOrigin, config_.priority);
            if (!send_all(registration.data(), registration.size(), error)) {
                close_socket(false);
                set_state(NetState::Error, error);
                continue;
            }
            hlog::info("Connected to Hyperion at {} with priority {}", endpoint, config_.priority);
            server_error_.clear();
            set_state(NetState::Connected, endpoint);
            backoff = 500ms;
            resend = true; // the server knows nothing about the current picture yet
        }

        FrameBuffer* frame = exchange_.take(250ms, stop_);
        const auto now = Clock::now();
        if (!frame && (resend || now - last_send >= kKeepAliveInterval))
            frame = exchange_.current();

        bool ok = true;
        if (frame) {
            ok = send_all(frame->message.data(), frame->message.size(), error);
            if (ok) {
                ++frames_sent_;
                last_send = now;
                resend = false;
            }
        }
        if (ok)
            ok = pump_replies(error);
        if (!ok) {
            hlog::warn("Connection to {} lost: {}", endpoint, error);
            close_socket(false);
            set_state(NetState::Error, error);
            wait_for(backoff);
        }
    }

    close_socket(true);
}
