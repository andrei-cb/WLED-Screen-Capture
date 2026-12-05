#pragma once

#include <filesystem>
#include <format>
#include <string_view>

// Minimal thread-safe file logger. Never call it per frame.
namespace hlog {

enum class Level { Info, Warning, Error };

void init(const std::filesystem::path& file);
void write(Level level, std::string_view message);

template <class... Args>
void info(std::format_string<Args...> fmt, Args&&... args)
{
    write(Level::Info, std::format(fmt, std::forward<Args>(args)...));
}

template <class... Args>
void warn(std::format_string<Args...> fmt, Args&&... args)
{
    write(Level::Warning, std::format(fmt, std::forward<Args>(args)...));
}

template <class... Args>
void error(std::format_string<Args...> fmt, Args&&... args)
{
    write(Level::Error, std::format(fmt, std::forward<Args>(args)...));
}

} // namespace hlog
