#pragma once

#include <chrono>
#include <filesystem>
#include <string>
#include <string_view>

using Clock = std::chrono::steady_clock;

std::string to_utf8(std::wstring_view text);
std::wstring to_wide(std::string_view text);

// %APPDATA%\WLEDScreenCap, created on first use.
const std::filesystem::path& app_data_dir();

std::string win32_error_text(unsigned long code);
std::string hresult_text(long hr);
