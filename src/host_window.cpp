#include "host_window.h"

#include "log.h"
#include "resource.h"

#include <commctrl.h>
#include <shellapi.h>
#include <windowsx.h>
#include <wtsapi32.h>

namespace {

constexpr UINT kTrayMessage = WM_APP + 1;
constexpr UINT kTrayId = 1;
enum MenuCommand : UINT { kCmdOpen = 1, kCmdToggle, kCmdExit };

// Opts the process into dark context menus when Windows uses dark mode. These uxtheme exports are
// undocumented (ordinal only) but stable since Windows 10 1903; missing exports are simply skipped.
void allow_dark_menus(HWND hwnd)
{
    HMODULE uxtheme = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!uxtheme)
        return;
    using SetPreferredAppMode = int(WINAPI*)(int);
    using AllowDarkModeForWindow = bool(WINAPI*)(HWND, bool);
    using FlushMenuThemes = void(WINAPI*)();
    auto set_mode = reinterpret_cast<SetPreferredAppMode>(GetProcAddress(uxtheme, MAKEINTRESOURCEA(135)));
    auto allow_window = reinterpret_cast<AllowDarkModeForWindow>(GetProcAddress(uxtheme, MAKEINTRESOURCEA(133)));
    auto flush = reinterpret_cast<FlushMenuThemes>(GetProcAddress(uxtheme, MAKEINTRESOURCEA(136)));
    if (set_mode)
        set_mode(1); // AllowDark: follow the system setting
    if (allow_window)
        allow_window(hwnd, true);
    if (flush)
        flush();
}

HICON load_small_icon(HINSTANCE instance, int id)
{
    HICON icon = nullptr;
    if (FAILED(LoadIconMetric(instance, MAKEINTRESOURCEW(id), LIM_SMALL, &icon)))
        icon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(id), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                             GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    return icon;
}

} // namespace

HostWindow::~HostWindow()
{
    if (hwnd_) {
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = hwnd_;
        nid.uID = kTrayId;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        WTSUnRegisterSessionNotification(hwnd_);
        DestroyWindow(hwnd_);
    }
    if (icon_active_)
        DestroyIcon(icon_active_);
    if (icon_inactive_)
        DestroyIcon(icon_inactive_);
}

bool HostWindow::create(HINSTANCE instance, Handlers handlers)
{
    instance_ = instance;
    handlers_ = std::move(handlers);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &HostWindow::window_proc;
    wc.hInstance = instance;
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);

    // A real (never shown) top-level window: message-only windows miss WM_DISPLAYCHANGE,
    // WM_POWERBROADCAST and the TaskbarCreated broadcast.
    hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW, kClassName, L"WLED Screen Capture", WS_POPUP, 0, 0, 0, 0, nullptr,
                            nullptr, instance, this);
    if (!hwnd_) {
        hlog::error("Could not create the host window");
        return false;
    }

    allow_dark_menus(hwnd_);
    taskbar_created_ = RegisterWindowMessageW(L"TaskbarCreated");
    WTSRegisterSessionNotification(hwnd_, NOTIFY_FOR_THIS_SESSION);
    icon_active_ = load_small_icon(instance, IDI_TRAY_ACTIVE);
    icon_inactive_ = load_small_icon(instance, IDI_TRAY_INACTIVE);
    add_icon();
    return true;
}

void HostWindow::add_icon()
{
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    nid.uCallbackMessage = kTrayMessage;
    nid.hIcon = capturing_ ? icon_active_ : icon_inactive_;
    wcsncpy_s(nid.szTip, tooltip_.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_ADD, &nid);
    nid.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &nid);
}

void HostWindow::set_state(bool capturing, const std::wstring& tooltip)
{
    if (!hwnd_ || (capturing == capturing_ && tooltip == tooltip_))
        return;
    capturing_ = capturing;
    tooltip_ = tooltip;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayId;
    nid.uFlags = NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    nid.hIcon = capturing_ ? icon_active_ : icon_inactive_;
    wcsncpy_s(nid.szTip, tooltip_.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void HostWindow::show_notification(const std::wstring& title, const std::wstring& text)
{
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayId;
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = NIIF_INFO | NIIF_RESPECT_QUIET_TIME;
    wcsncpy_s(nid.szInfoTitle, title.c_str(), _TRUNCATE);
    wcsncpy_s(nid.szInfo, text.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void HostWindow::show_menu(int x, int y)
{
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, kCmdOpen, L"Open WLED Screen Capture");
    SetMenuDefaultItem(menu, kCmdOpen, FALSE);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdToggle, capturing_ ? L"Stop capture" : L"Start capture");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdExit, L"Exit");

    // Required so the menu closes when the user clicks elsewhere.
    SetForegroundWindow(hwnd_);
    UINT flags = TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY;
    flags |= GetSystemMetrics(SM_MENUDROPALIGNMENT) ? TPM_RIGHTALIGN : TPM_LEFTALIGN;
    const UINT command = static_cast<UINT>(TrackPopupMenuEx(menu, flags, x, y, hwnd_, nullptr));
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    DestroyMenu(menu);

    switch (command) {
    case kCmdOpen:
        if (handlers_.open) handlers_.open();
        break;
    case kCmdToggle:
        if (handlers_.toggle_capture) handlers_.toggle_capture();
        break;
    case kCmdExit:
        if (handlers_.exit) handlers_.exit();
        break;
    default:
        break;
    }
}

LRESULT CALLBACK HostWindow::window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* self = reinterpret_cast<HostWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self && self->hwnd_ == hwnd)
        return self->handle(message, wparam, lparam);
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

LRESULT HostWindow::handle(UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == taskbar_created_ && taskbar_created_ != 0) {
        add_icon(); // Explorer restarted
        return 0;
    }

    switch (message) {
    case kTrayMessage:
        switch (LOWORD(lparam)) {
        case NIN_SELECT:
        case NIN_KEYSELECT:
            if (handlers_.open) handlers_.open();
            break;
        case WM_CONTEXTMENU:
            show_menu(GET_X_LPARAM(wparam), GET_Y_LPARAM(wparam));
            break;
        default:
            break;
        }
        return 0;

    case kShowMessage:
        if (handlers_.open) handlers_.open();
        return 0;

    case WM_CLOSE: // e.g. taskkill without /F, installers
        if (handlers_.exit) handlers_.exit();
        return 0;

    case WM_ENDSESSION: // logoff / shutdown: release the LEDs before the process is terminated
        if (wparam && handlers_.exit) handlers_.exit();
        return 0;

    case WM_DISPLAYCHANGE:
        if (handlers_.displays_changed) handlers_.displays_changed();
        break;

    case WM_WTSSESSION_CHANGE:
        if (wparam == WTS_SESSION_LOCK && handlers_.session_locked)
            handlers_.session_locked(true);
        else if (wparam == WTS_SESSION_UNLOCK && handlers_.session_locked)
            handlers_.session_locked(false);
        return 0;

    case WM_POWERBROADCAST:
        if (wparam == PBT_APMSUSPEND && !suspended_) {
            suspended_ = true;
            if (handlers_.power_suspended) handlers_.power_suspended(true);
        } else if ((wparam == PBT_APMRESUMEAUTOMATIC || wparam == PBT_APMRESUMESUSPEND) && suspended_) {
            suspended_ = false;
            if (handlers_.power_suspended) handlers_.power_suspended(false);
        }
        return TRUE;

    default:
        break;
    }
    return DefWindowProcW(hwnd_, message, wparam, lparam);
}
