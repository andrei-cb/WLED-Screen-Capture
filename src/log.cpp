#include "log.h"

#include <windows.h>

#include <cstdio>
#include <mutex>

namespace hlog {
namespace {

std::mutex g_mutex;
FILE* g_file = nullptr;
constexpr std::uintmax_t kMaxLogSize = 2 * 1024 * 1024;

} // namespace

void init(const std::filesystem::path& file)
{
    std::lock_guard lock(g_mutex);
    std::error_code ec;
    if (std::filesystem::exists(file, ec) && std::filesystem::file_size(file, ec) > kMaxLogSize) {
        auto previous = file;
        previous += L".1";
        std::filesystem::remove(previous, ec);
        std::filesystem::rename(file, previous, ec);
    }
    g_file = _wfsopen(file.c_str(), L"ab", _SH_DENYWR);
}

void write(Level level, std::string_view message)
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    const char* tag = level == Level::Error ? "ERROR" : level == Level::Warning ? "WARN " : "INFO ";
    const std::string line = std::format("{:04}-{:02}-{:02} {:02}:{:02}:{:02}.{:03} [{}] {}\n", t.wYear, t.wMonth,
                                         t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, tag, message);
    OutputDebugStringA(line.c_str());
    std::lock_guard lock(g_mutex);
    if (g_file) {
        std::fwrite(line.data(), 1, line.size(), g_file);
        std::fflush(g_file);
    }
}

} // namespace hlog
