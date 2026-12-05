#include "application.h"
#include "host_window.h"
#include "log.h"
#include "util.h"

#include <winsock2.h>
#include <windows.h>

#include <cwchar>
#include <exception>

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR command_line, int)
{
    // Single instance: a second launch just brings the running one to the front.
    HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\WLEDScreenCap.SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND existing = FindWindowW(HostWindow::kClassName, nullptr)) {
            DWORD process_id = 0;
            GetWindowThreadProcessId(existing, &process_id);
            AllowSetForegroundWindow(process_id);
            PostMessageW(existing, HostWindow::kShowMessage, 0, 0);
        }
        if (mutex)
            CloseHandle(mutex);
        return 0;
    }

    hlog::init(app_data_dir() / L"WLEDScreenCap.log");
    hlog::info("WLED Screen Capture {} starting", APP_VERSION);

    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);

    const bool start_hidden = command_line && (std::wcsstr(command_line, L"--minimized") ||
                                               std::wcsstr(command_line, L"/minimized"));
    int exit_code = 0;
    try {
        exit_code = run_application(instance, start_hidden);
    } catch (const std::exception& e) {
        hlog::error("Fatal error: {}", e.what());
        MessageBoxW(nullptr, to_wide(e.what()).c_str(), L"WLED Screen Capture", MB_ICONERROR);
        exit_code = 1;
    }

    WSACleanup();
    if (mutex)
        CloseHandle(mutex);
    hlog::info("Stopped");
    return exit_code;
}
