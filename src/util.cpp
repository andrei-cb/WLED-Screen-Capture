#include "util.h"

#include <windows.h>
#include <shlobj.h>

#include <format>

std::string to_utf8(std::wstring_view text)
{
    if (text.empty())
        return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0,
                                         nullptr, nullptr);
    std::string out(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr);
    return out;
}

std::wstring to_wide(std::string_view text)
{
    if (text.empty())
        return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

const std::filesystem::path& app_data_dir()
{
    static const std::filesystem::path dir = [] {
        std::filesystem::path base;
        PWSTR raw = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, KF_FLAG_CREATE, nullptr, &raw)))
            base = raw;
        CoTaskMemFree(raw);
        if (base.empty())
            base = std::filesystem::temp_directory_path();
        auto path = base / L"WLEDScreenCap";
        std::error_code ec;
        std::filesystem::create_directories(path, ec);
        return path;
    }();
    return dir;
}

std::string win32_error_text(unsigned long code)
{
    wchar_t* buffer = nullptr;
    const DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                            FORMAT_MESSAGE_IGNORE_INSERTS,
                                        nullptr, code, 0, reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
    std::wstring message = length ? std::wstring(buffer, length) : std::wstring();
    LocalFree(buffer);
    while (!message.empty() && (message.back() == L'\r' || message.back() == L'\n' || message.back() == L' ' ||
                                message.back() == L'.'))
        message.pop_back();
    return to_utf8(message);
}

std::string hresult_text(long hr)
{
    const char* name = nullptr;
    switch (static_cast<HRESULT>(hr)) {
    case DXGI_ERROR_ACCESS_LOST: name = "DXGI_ERROR_ACCESS_LOST"; break;
    case DXGI_ERROR_ACCESS_DENIED: name = "DXGI_ERROR_ACCESS_DENIED"; break;
    case DXGI_ERROR_DEVICE_REMOVED: name = "DXGI_ERROR_DEVICE_REMOVED"; break;
    case DXGI_ERROR_DEVICE_RESET: name = "DXGI_ERROR_DEVICE_RESET"; break;
    case DXGI_ERROR_INVALID_CALL: name = "DXGI_ERROR_INVALID_CALL"; break;
    case DXGI_ERROR_NOT_CURRENTLY_AVAILABLE: name = "DXGI_ERROR_NOT_CURRENTLY_AVAILABLE"; break;
    case DXGI_ERROR_SESSION_DISCONNECTED: name = "DXGI_ERROR_SESSION_DISCONNECTED"; break;
    case DXGI_ERROR_UNSUPPORTED: name = "DXGI_ERROR_UNSUPPORTED"; break;
    case DXGI_ERROR_WAIT_TIMEOUT: name = "DXGI_ERROR_WAIT_TIMEOUT"; break;
    case E_ACCESSDENIED: name = "E_ACCESSDENIED"; break;
    case E_INVALIDARG: name = "E_INVALIDARG"; break;
    case E_OUTOFMEMORY: name = "E_OUTOFMEMORY"; break;
    default: break;
    }
    const std::string text = name ? std::string(name) : win32_error_text(static_cast<unsigned long>(hr));
    return std::format("0x{:08X}{}{}", static_cast<unsigned long>(hr), text.empty() ? "" : " ", text);
}
