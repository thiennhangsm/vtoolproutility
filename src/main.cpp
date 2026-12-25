#include "AppPaths.h"
#include "MainWindow.h"
#include "Theme.h"
#include "WinUtil.h"
#include "protect.hpp"

#include <commctrl.h>
#include <fstream>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int showCmd) {
    const auto logFile = AppPaths::StartupLog();
    if (!WinUtil::IsAdministrator()) {
        if (!WinUtil::ElevateIfNeeded()) {
            MessageBoxW(nullptr,
                        L"V-Tool Pro must run as Administrator.\n\nRight-click the exe and choose Run as administrator.",
                        L"Administrator required", MB_OK | MB_ICONWARNING);
        }
        return 0;
    }

    protect::StartWatchdog();

    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    ULONG_PTR gdipToken = 0;
    Gdiplus::GdiplusStartupInput gdipInput;
    const auto gdipStatus = Gdiplus::GdiplusStartup(&gdipToken, &gdipInput, nullptr);
    if (gdipStatus != Gdiplus::Ok) {
        std::wofstream(logFile, std::ios::app) << L"GdiplusStartup failed: " << static_cast<int>(gdipStatus) << L"\n";
        return 1;
    }

    Theme::Init();

    try {
        std::wofstream mainLog(logFile, std::ios::app);
        mainLog << L"Main entered\n" << std::flush;
        MainWindow window;
        mainLog << L"MainWindow constructed\n" << std::flush;
        if (!window.Create(showCmd)) {
            MessageBoxW(nullptr, L"Could not create main window.", L"Fatal", MB_OK | MB_ICONERROR);
            Gdiplus::GdiplusShutdown(gdipToken);
            return 1;
        }
        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        std::wofstream(logFile, std::ios::app) << L"Application.Run finished normally\n";
    } catch (...) {
        std::wofstream(logFile, std::ios::app) << L"EXCEPTION in main\n";
        MessageBoxW(nullptr, L"Startup Error", L"V-Tool Pro - Fatal Error", MB_OK | MB_ICONERROR);
    }

    Gdiplus::GdiplusShutdown(gdipToken);
    return 0;
}