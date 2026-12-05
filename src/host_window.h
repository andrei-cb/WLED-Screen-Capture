#pragma once

#include <windows.h>

#include <functional>
#include <string>

// Invisible top-level window that owns the notification-area icon and receives system broadcasts
// (display changes, session lock, suspend/resume). Lives on the UI thread; Slint's event loop
// dispatches its messages.
class HostWindow {
public:
    struct Handlers {
        std::function<void()> open;
        std::function<void()> toggle_capture;
        std::function<void()> exit;
        std::function<void()> displays_changed;
        std::function<void(bool locked)> session_locked;
        std::function<void(bool suspended)> power_suspended;
    };

    static constexpr const wchar_t* kClassName = L"WLEDScreenCap.Host";
    static constexpr UINT kShowMessage = WM_APP + 2; // posted by a second instance

    HostWindow() = default;
    ~HostWindow();
    HostWindow(const HostWindow&) = delete;
    HostWindow& operator=(const HostWindow&) = delete;

    bool create(HINSTANCE instance, Handlers handlers);
    void set_state(bool capturing, const std::wstring& tooltip);
    void show_notification(const std::wstring& title, const std::wstring& text);

private:
    static LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
    LRESULT handle(UINT message, WPARAM wparam, LPARAM lparam);
    void add_icon();
    void show_menu(int x, int y);

    HWND hwnd_ = nullptr;
    HINSTANCE instance_ = nullptr;
    Handlers handlers_;
    HICON icon_active_ = nullptr;
    HICON icon_inactive_ = nullptr;
    bool capturing_ = false;
    bool suspended_ = false;
    std::wstring tooltip_ = L"WLED Screen Capture";
    UINT taskbar_created_ = 0;
};
