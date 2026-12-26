#include "MainWindow.h"

#include "AppPaths.h"
#include "AutoUpdater.h"
#include "MdmKitInstaller.h"
#include "resource.h"
#include "Theme.h"
#include "ToolRunner.h"
#include "VToolDialog.h"
#include "WinUtil.h"
#include "app.hpp"
#include "autosign.hpp"
#include "device.hpp"
#include "notify.hpp"
#include "tweaks.hpp"
#include "util.hpp"

#include <gdiplus.h>
#include <commctrl.h>
#include <objidl.h>
#include <objbase.h>
#include <windowsx.h>
#include <tlhelp32.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <future>
#include <map>
#include <mutex>
#include <regex>
#include <vector>

namespace {

constexpr wchar_t kMainClass[] = L"VToolMainWindow";

constexpr wchar_t kProcessingStatus[] = L"Processing MDM Bypass...";

constexpr UINT_PTR kIdBtnStart = 1001;
constexpr UINT_PTR kIdBtnKill = 1002;
constexpr UINT_PTR kIdCopySerial = 1003;
constexpr UINT_PTR kIdBtnInstallApp = 1004;

constexpr uint32_t kMbOkCancel = 0x00000001;
constexpr uint32_t kMbIconInformation = 0x00000040;
constexpr uint32_t kMbDefButton1 = 0x00000000;
constexpr uint32_t kMbTopmost = 0x00040000;
constexpr uint32_t kMbSetForeground = 0x00010000;
constexpr uint32_t kMbTaskModal = 0x00002000;
constexpr int kMbIdOk = 1;

constexpr int kHeaderH = 52;
constexpr int kBottomBarH = 36;
constexpr int kSidebarW = 224;

struct DeviceSnapPayload {
    DeviceSnapshot snap;
    bool verbose;
};

MainWindow* Ptr(HWND hwnd) {
    return reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
}

Gdiplus::GraphicsPath* RoundedRect(const Gdiplus::Rect& bounds, int radius) {
    auto* path = new Gdiplus::GraphicsPath();
    const int d = std::max(2, radius * 2);
    path->AddArc(bounds.X, bounds.Y, d, d, 180.0f, 90.0f);
    path->AddArc(bounds.X + bounds.Width - d, bounds.Y, d, d, 270.0f, 90.0f);
    path->AddArc(bounds.X + bounds.Width - d, bounds.Y + bounds.Height - d, d, d, 0.0f, 90.0f);
    path->AddArc(bounds.X, bounds.Y + bounds.Height - d, d, d, 90.0f, 90.0f);
    path->CloseFigure();
    return path;
}

void FillRounded(Gdiplus::Graphics& g, const Gdiplus::Rect& r, int radius, COLORREF c) {
    std::unique_ptr<Gdiplus::GraphicsPath> path(RoundedRect(r, radius));
    Gdiplus::SolidBrush brush(Theme::ToGdi(GetRValue(c), GetGValue(c), GetBValue(c)));
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.FillPath(&brush, path.get());
}

void FillRoundedGradient(Gdiplus::Graphics& g, const Gdiplus::Rect& r, int radius, Gdiplus::Color c1, Gdiplus::Color c2) {
    std::unique_ptr<Gdiplus::GraphicsPath> path(RoundedRect(r, radius));
    Gdiplus::LinearGradientBrush brush(Gdiplus::Point(r.X, r.Y), Gdiplus::Point(r.X + r.Width, r.Y + r.Height), c1, c2);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.FillPath(&brush, path.get());
}

void StrokeRounded(Gdiplus::Graphics& g, const Gdiplus::Rect& r, int radius, COLORREF c, Gdiplus::REAL w = 1.0f) {
    std::unique_ptr<Gdiplus::GraphicsPath> path(RoundedRect(r, radius));
    Gdiplus::Pen pen(Theme::ToGdi(GetRValue(c), GetGValue(c), GetBValue(c)), w);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.DrawPath(&pen, path.get());
}

std::wstring CleanVal(const std::wstring& raw) {
    if (raw.empty()) return {};
    for (const auto& line : WinUtil::SplitLines(raw)) {
        std::wstring v = WinUtil::Trim(line);
        if (v.empty() || v == L"(null)" || v == L"(empty)") continue;
        const auto upper = WinUtil::ToUpper(v);
        if (upper.find(L"ERROR") != std::wstring::npos) continue;
        if (upper.find(L"MUX ERROR") != std::wstring::npos) continue;
        if (upper.find(L"NO DEVICE") != std::wstring::npos) continue;
        if (upper.find(L"USAGE:") != std::wstring::npos) continue;
        if (upper.rfind(L"WARNING", 0) == 0) continue;
        return v;
    }
    return {};
}

std::wstring MapFriendlyModel(const std::wstring& raw) {
    if (raw.empty()) return L"Apple iOS Device";
    static const std::map<std::wstring, std::wstring> kMap = {
        {L"iPhone10,1", L"iPhone 8"}, {L"iPhone10,4", L"iPhone 8"},
        {L"iPhone10,2", L"iPhone 8 Plus"}, {L"iPhone10,5", L"iPhone 8 Plus"},
        {L"iPhone10,3", L"iPhone X"}, {L"iPhone10,6", L"iPhone X"},
        {L"iPhone11,8", L"iPhone XR"}, {L"iPhone11,2", L"iPhone XS"},
        {L"iPhone11,4", L"iPhone XS Max"}, {L"iPhone11,6", L"iPhone XS Max"},
        {L"iPhone12,1", L"iPhone 11"}, {L"iPhone12,3", L"iPhone 11 Pro"},
        {L"iPhone12,5", L"iPhone 11 Pro Max"}, {L"iPhone12,8", L"iPhone SE (2nd gen)"},
        {L"iPhone13,1", L"iPhone 12 mini"}, {L"iPhone13,2", L"iPhone 12"},
        {L"iPhone13,3", L"iPhone 12 Pro"}, {L"iPhone13,4", L"iPhone 12 Pro Max"},
        {L"iPhone14,4", L"iPhone 13 mini"}, {L"iPhone14,5", L"iPhone 13"},
        {L"iPhone14,2", L"iPhone 13 Pro"}, {L"iPhone14,3", L"iPhone 13 Pro Max"},
        {L"iPhone14,6", L"iPhone SE (3rd gen)"}, {L"iPhone14,7", L"iPhone 14"},
        {L"iPhone14,8", L"iPhone 14 Plus"}, {L"iPhone15,2", L"iPhone 14 Pro"},
        {L"iPhone15,3", L"iPhone 14 Pro Max"}, {L"iPhone15,4", L"iPhone 15"},
        {L"iPhone15,5", L"iPhone 15 Plus"}, {L"iPhone16,1", L"iPhone 15 Pro"},
        {L"iPhone16,2", L"iPhone 15 Pro Max"}, {L"iPhone17,1", L"iPhone 16 Pro"},
        {L"iPhone17,2", L"iPhone 16 Pro Max"}, {L"iPhone17,3", L"iPhone 16"},
        {L"iPhone17,4", L"iPhone 16 Plus"},
    };
    auto it = kMap.find(raw);
    return it != kMap.end() ? it->second : raw;
}

std::wstring DisplayValue(const std::wstring& value) {
    std::wstring text = WinUtil::Trim(value);
    const auto sep = text.rfind(L':');
    if (sep != std::wstring::npos) text = WinUtil::Trim(text.substr(sep + 1));
    if (text.empty() || text == L"--" || text == L"N/A") return L"-";
    return text;
}

bool BitmapFromResource(int resourceId, std::unique_ptr<Gdiplus::Bitmap>& out) {
    std::vector<unsigned char> data;
    if (!AppPaths::LoadResourceBytes(resourceId, data) || data.empty()) return false;
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, data.size());
    if (!mem) return false;
    void* p = GlobalLock(mem);
    memcpy(p, data.data(), data.size());
    GlobalUnlock(mem);
    IStream* stream = nullptr;
    if (CreateStreamOnHGlobal(mem, TRUE, &stream) != S_OK) return false;
    auto bmp = std::make_unique<Gdiplus::Bitmap>(stream, FALSE);
    stream->Release();
    if (!bmp || bmp->GetLastStatus() != Gdiplus::Ok) return false;
    out = std::move(bmp);
    return true;
}

std::wstring Lower(const std::wstring& s) {
    std::wstring r = s;
    std::transform(r.begin(), r.end(), r.begin(), ::towlower);
    return r;
}

bool RestoreLooksSuccessful(const std::wstring& text, int rc, std::optional<int> restoreRc, bool sawFailure) {
    const auto low = Lower(text);
    const bool marker =
        low.find(L"restore successful") != std::wstring::npos ||
        low.find(L"restore completed") != std::wstring::npos ||
        low.find(L"finished successfully") != std::wstring::npos ||
        low.find(L"100% finished") != std::wstring::npos ||
        low.find(L"100.0% finished") != std::wstring::npos ||
        low.find(L"sent 100.0%") != std::wstring::npos ||
        low.find(L"sent 100%") != std::wstring::npos;
    if (restoreRc && *restoreRc == 0 && (marker || rc == 0)) return true;
    if (rc == 0 && marker) return true;
    if (marker && low.find(L"multiple errors downloading files") == std::wstring::npos) return true;
    if (restoreRc) return *restoreRc == 0;
    return rc == 0 && !sawFailure;
}

std::wstring BuildEnvironmentBlock(const std::map<std::wstring, std::wstring>& extra) {
    wchar_t* block = GetEnvironmentStringsW();
    if (!block) return {};
    std::wstring result;
    for (const wchar_t* p = block; *p;) {
        result += p;
        result += L'\0';
        p += wcslen(p) + 1;
    }
    FreeEnvironmentStringsW(block);
    for (const auto& [k, v] : extra) {
        result += k + L'=' + v + L'\0';
    }
    result += L'\0';
    return result;
}

int KillProcessByNames(const wchar_t* const names[], size_t count) {
    int killed = 0;
    const DWORD self = GetCurrentProcessId();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe{sizeof(pe)};
    if (Process32FirstW(snap, &pe)) {
        do {
            if (pe.th32ProcessID == self) continue;
            bool match = false;
            for (size_t i = 0; i < count; ++i) {
                if (_wcsicmp(pe.szExeFile, names[i]) == 0) {
                    match = true;
                    break;
                }
            }
            if (!match) continue;
            HANDLE proc = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pe.th32ProcessID);
            if (proc) {
                if (TerminateProcess(proc, 1)) ++killed;
                WaitForSingleObject(proc, 3000);
                CloseHandle(proc);
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return killed;
}

const wchar_t* kRestoreToolNames[] = {
    L"sys.temp.dll", L"sys.temp.exe", L"sys.temp",
    L"idevicebackup2.exe", L"idevicebackup.exe", L"ideviceactivation.exe",
    L"device_helper.exe", L"deviceinfo.dll", L"deviceinfo.exe", L"deviceinfo",
    L"finish.dll", L"finish.exe", L"finish",
    L"activate.dll", L"actv2.exe", L"bkmeta.dll",
    L"airtraffic_host.exe", L"pymobiledevice3.exe",
};

struct ServiceCardInfo {
    COLORREF accent;
    const wchar_t* title;
    const wchar_t* desc;
};

const ServiceCardInfo kServiceCards[3] = {
    {RGB(37, 99, 235), L"Hide iCloud (iOS 18 - 26)", L"Supports iOS 18.0 \x2013 26.x \u2014 Direct USB (No App Needed)"},
    {RGB(124, 58, 237), L"Hide iCloud (iOS 27+)", L"Supports up to iOS 27.3.1 \u2014 Step 1: Install App \x00B7 Step 2: Start"},
    {RGB(234, 88, 12), L"Bypass MDM (All iOS)", L"Supports up to iOS 27.3.1 \u2014 Keep Wi-Fi OFF After Restart"},
};

const wchar_t* kHideOptTitles[6] = {
    L"Disable OTA",
    L"Block Erase",
    L"Screen Time",
    L"Delete Agent",
    L"Skip MDM",
    L"Hide iCloud",
};

const uint32_t kHideOptFlags[6] = {
    ng::Tweak_DisableOTA,
    ng::Tweak_BlockEraseAll,
    ng::Tweak_DisableScreenTime,
    ng::Tweak_DeleteSTAgent,
    ng::Tweak_SkipMDM,
    ng::Tweak_HideICloud,
};

} // namespace

MainWindow::MainWindow() : paths_(AppPaths::ExeDirectory()) {
    std::wofstream(AppPaths::StartupLog(), std::ios::app) << L"MainWindow ctor done\n" << std::flush;
}

MainWindow::~MainWindow() {
    cancelRequested_ = true;
    StopTimers();
    KillRunningScript();
    KillLingeringRestoreTools();
    if (worker_.joinable()) {
        try {
            worker_.join();
        } catch (...) {
        }
    }
}

bool MainWindow::Create(int showCmd) {
    HINSTANCE inst = GetModuleHandleW(nullptr);
    RegisterWindowClasses(inst);

    constexpr DWORD kStyle = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
    hwnd_ = CreateWindowExW(WS_EX_APPWINDOW, kMainClass, VToolApp::DisplayName, kStyle,
                            CW_USEDEFAULT, CW_USEDEFAULT, 820, 540, nullptr, nullptr, inst, this);
    if (!hwnd_) return false;
    HICON hIco = LoadIconW(inst, MAKEINTRESOURCEW(IDI_APP_ICON));
    if (hIco) {
        SendMessageW(hwnd_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hIco));
        SendMessageW(hwnd_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hIco));
    }
    SetWindowTextW(hwnd_, VToolApp::DisplayName);
    SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);

    SetWindowLongPtrW(hwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    CreateChildControls(inst);
    LoadImages();
    kitDownloading_ = true;
    SetStartButtonEnabled(false);

    ShowWindow(hwnd_, showCmd);
    UpdateWindow(hwnd_);
    StartTimers();
    std::thread([this]() { OnShown(); }).detach();
    return true;
}

void MainWindow::RegisterWindowClasses(HINSTANCE inst) {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = WndProcStatic;
    wc.hInstance = inst;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(IDI_APP_ICON));
    wc.hIconSm = LoadIconW(inst, MAKEINTRESOURCEW(IDI_APP_ICON));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kMainClass;
    RegisterClassExW(&wc);
}

void MainWindow::CreateChildControls(HINSTANCE inst) {
    const DWORD style = WS_CHILD | WS_VISIBLE | BS_OWNERDRAW;
    hwndBtnKill_ = CreateWindowExW(0, L"BUTTON", L"Cancel", WS_CHILD | BS_OWNERDRAW, 0, 0, 104, 42, hwnd_,
                                   reinterpret_cast<HMENU>(kIdBtnKill), inst, nullptr);
    hwndCopySerial_ = CreateWindowExW(0, L"BUTTON", L"", style, 0, 0, 22, 22, hwnd_,
                                      reinterpret_cast<HMENU>(kIdCopySerial), inst, nullptr);
    hwndBtnInstallApp_ = CreateWindowExW(0, L"BUTTON", L"Install App", WS_CHILD | BS_OWNERDRAW, 0, 0, 10, 10,
                                         hwnd_, reinterpret_cast<HMENU>(kIdBtnInstallApp), inst, nullptr);
    hwndBtnStart_ = CreateWindowExW(0, L"BUTTON", btnText_.c_str(), style, 0, 0, 10, 10, hwnd_,
                                    reinterpret_cast<HMENU>(kIdBtnStart), inst, nullptr);
    LayoutUi();
    RefreshActionButtons();
}

void MainWindow::LoadImages() {
    BitmapFromResource(IDR_LOGO_PNG, logoBitmap_);
    BitmapFromResource(IDR_PHONE_PNG, phoneBitmap_);
}

void MainWindow::StartTimers() {
    SetTimer(hwnd_, kTimerLog, kLogMs, nullptr);
    SetTimer(hwnd_, kTimerPoll, kPollMs, nullptr);
    SetTimer(hwnd_, kTimerAnim, kAnimMs, nullptr);
}

void MainWindow::StopTimers() {
    KillTimer(hwnd_, kTimerPoll);
    KillTimer(hwnd_, kTimerLog);
    KillTimer(hwnd_, kTimerProgress);
    KillTimer(hwnd_, kTimerAnim);
}

void MainWindow::RedrawUi() {
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::LayoutUi() {
    if (!hwnd_) return;
    RECT client{};
    GetClientRect(hwnd_, &client);
    const int w = client.right;
    const int h = client.bottom - kBottomBarH;

    const int rightX = kSidebarW + 16;
    const int rightW = std::max(340, w - rightX - 16);

    // Copy Serial button on row 3 (Serial) of single-column Device Details Card
    const int btnH = 42;
    const int btnY = h - 16 - btnH;
    const int statusY = btnY - 10 - 32 - 12 - 6 - 20;
    const int devCardY = kHeaderH + 12;
    const bool showHideOpts =
        (serviceMode_ == ServiceMode::HiddenIos18_26 || serviceMode_ == ServiceMode::HiddenIos27);
    const int optsReserve = showHideOpts ? 72 : 0;
    const int devCardH = std::max(156, statusY - 14 - optsReserve - devCardY);
    const int phoneAreaW = std::min(184, std::max(148, devCardH - 16));
    const int listX = rightX + phoneAreaW + 14;
    const int listW = rightW - phoneAreaW - 28;
    const int rowH = (devCardH - 18) / 6;
    const int serialRowY = devCardY + 9 + 3 * rowH;
    if (ShouldShowLicenseMask() || ShouldShowMenuPicker()) {
        if (hwndCopySerial_) ShowWindow(hwndCopySerial_, SW_HIDE);
        if (hwndBtnInstallApp_) ShowWindow(hwndBtnInstallApp_, SW_HIDE);
        if (hwndBtnStart_) ShowWindow(hwndBtnStart_, SW_HIDE);
        if (hwndBtnKill_) ShowWindow(hwndBtnKill_, SW_HIDE);
        RedrawUi();
        return;
    }

    ShowWindow(hwndCopySerial_, SW_SHOW);
    SetWindowPos(hwndCopySerial_, nullptr, listX + listW - 22, serialRowY + (rowH - 22) / 2, 22, 22, SWP_NOZORDER);

    // Bottom action buttons in right workspace
    const bool showCancel = busy_.load() || autosign::Manager::Instance().IsBusy();
    const int cancelW = 104;
    const int gap = 10;
    const int availBtnW = rightW - (showCancel ? (cancelW + gap) : 0);
    if (serviceMode_ == ServiceMode::HiddenIos27) {
        const int installW = std::min(148, availBtnW / 2);
        SetWindowPos(hwndBtnInstallApp_, nullptr, rightX, btnY, installW, btnH, SWP_NOZORDER | SWP_SHOWWINDOW);
        SetWindowPos(hwndBtnStart_, nullptr, rightX + installW + gap, btnY, availBtnW - installW - gap, btnH,
                     SWP_NOZORDER | SWP_SHOWWINDOW);
    } else {
        ShowWindow(hwndBtnInstallApp_, SW_HIDE);
        SetWindowPos(hwndBtnStart_, nullptr, rightX, btnY, availBtnW, btnH, SWP_NOZORDER | SWP_SHOWWINDOW);
    }
    if (showCancel) {
        SetWindowPos(hwndBtnKill_, nullptr, rightX + availBtnW + gap, btnY, cancelW, btnH,
                     SWP_NOZORDER | SWP_SHOWWINDOW);
    } else {
        ShowWindow(hwndBtnKill_, SW_HIDE);
    }

    RedrawUi();
}

LRESULT CALLBACK MainWindow::WndProcStatic(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    MainWindow* self = Ptr(hwnd);
    if (self) return self->WndProc(msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT MainWindow::WndProc(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_SIZE:
            LayoutUi();
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd_, &ps);
            RECT client{};
            GetClientRect(hwnd_, &client);
            const int cw = std::max(1L, client.right);
            const int ch = std::max(1L, client.bottom);
            HDC memDc = CreateCompatibleDC(hdc);
            HBITMAP memBmp = CreateCompatibleBitmap(hdc, cw, ch);
            HGDIOBJ oldBmp = SelectObject(memDc, memBmp);
            PaintAll(memDc, client);
            BitBlt(hdc, 0, 0, cw, ch, memDc, 0, 0, SRCCOPY);
            SelectObject(memDc, oldBmp);
            DeleteObject(memBmp);
            DeleteDC(memDc);
            EndPaint(hwnd_, &ps);
            return 0;
        }
        case WM_TIMER:
            if (wp == kTimerPoll) {
                TriggerDeviceRefreshAsync(false);
            } else if (wp == kTimerLog) {
                PumpLogs();
            } else if (wp == kTimerAnim) {
                RECT logoR{8, 4, kSidebarW - 8, 60};
                InvalidateRect(hwnd_, &logoR, FALSE);
                if (busy_ || autosign::Manager::Instance().IsBusy()) {
                    const int idx = static_cast<int>(serviceMode_);
                    if (idx >= 0 && idx < 3 && serviceRowRects_[idx].right > serviceRowRects_[idx].left) {
                        InvalidateRect(hwnd_, &serviceRowRects_[idx], FALSE);
                    }
                    RECT client{};
                    GetClientRect(hwnd_, &client);
                    const int progInvTop = std::max(0L, client.bottom - kBottomBarH - 140);
                    RECT progR{kSidebarW + 16, progInvTop, client.right - 16, client.bottom - kBottomBarH};
                    InvalidateRect(hwnd_, &progR, FALSE);
                    if (busy_ && hwndBtnStart_) InvalidateRect(hwndBtnStart_, nullptr, FALSE);
                    if (autosign::Manager::Instance().IsBusy() && hwndBtnInstallApp_) {
                        InvalidateRect(hwndBtnInstallApp_, nullptr, FALSE);
                    }
                }
            }
            return 0;
        case WM_COMMAND:
            if (LOWORD(wp) == kIdBtnStart) StartRemoveMdmClicked();
            else if (LOWORD(wp) == kIdBtnInstallApp) InstallAppClicked();
            else if (LOWORD(wp) == kIdBtnKill) KillAndCleanClicked();
            else if (LOWORD(wp) == kIdCopySerial) CopySerialToClipboard();
            return 0;
        case WM_LBUTTONDOWN:
            OnLButtonDown(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            return 0;
        case WM_CTLCOLORBTN:
            SetBkMode(reinterpret_cast<HDC>(wp), TRANSPARENT);
            return reinterpret_cast<LRESULT>(GetStockObject(NULL_BRUSH));
        case WM_DRAWITEM: {
            auto* di = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
            const RECT& rc = di->rcItem;
            const int bw = std::max(1L, rc.right - rc.left);
            const int bh = std::max(1L, rc.bottom - rc.top);
            HDC memDc = CreateCompatibleDC(di->hDC);
            HBITMAP memBmp = CreateCompatibleBitmap(di->hDC, bw, bh);
            HGDIOBJ oldBmp = SelectObject(memDc, memBmp);
            const RECT localRc{0, 0, bw, bh};
            HBRUSH hBgBrush = CreateSolidBrush(di->CtlID == kIdCopySerial ? Theme::CardBg() : Theme::Bg());
            FillRect(memDc, &localRc, hBgBrush);
            DeleteObject(hBgBrush);
            {
                Gdiplus::Graphics g(memDc);
                g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
                g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
                const bool hover = (di->itemState & (ODS_SELECTED | ODS_FOCUS)) != 0;
                if (di->CtlID == kIdBtnStart) {
                    DrawStartButton(g, localRc, hover, IsWindowEnabled(di->hwndItem) != FALSE);
                } else if (di->CtlID == kIdBtnInstallApp) {
                    DrawInstallAppButton(g, localRc, hover, IsWindowEnabled(di->hwndItem) != FALSE);
                } else if (di->CtlID == kIdBtnKill) {
                    DrawKillButton(g, localRc, hover);
                } else if (di->CtlID == kIdCopySerial) {
                    DrawCopyButton(g, localRc, hover);
                }
            }
            BitBlt(di->hDC, rc.left, rc.top, bw, bh, memDc, 0, 0, SRCCOPY);
            SelectObject(memDc, oldBmp);
            DeleteObject(memBmp);
            DeleteDC(memDc);
            return TRUE;
        }
        case WM_APP_DEVICE_SNAP: {
            auto* payload = reinterpret_cast<DeviceSnapPayload*>(lp);
            if (payload) {
                UpdateDeviceUi(payload->snap, payload->verbose);
                delete payload;
            }
            isPolling_ = false;
            return 0;
        }
        case WM_APP_SERIAL_DONE:
            if (lastSnap_) RefreshSerialRow(*lastSnap_);
            RefreshBanner();
            RefreshActionButtons();
            LayoutUi();
            return 0;
        case WM_APP_UI_DEVICE: {
            auto* payload = reinterpret_cast<DeviceSnapPayload*>(lp);
            if (payload) {
                UpdateDeviceUi(payload->snap, payload->verbose);
                delete payload;
            }
            return 0;
        }
        case WM_APP_INVOKE_PROGRESS: {
            int val = -1;
            std::wstring st;
            {
                std::lock_guard<std::mutex> lock(progressMutex_);
                val = pendingProgress_;
                st = pendingStatus_;
                pendingStatus_.clear();
                pendingProgress_ = -1;
                progressScheduled_ = false;
            }
            ApplyProgressUi(val, st, true);
            {
                std::lock_guard<std::mutex> lock(progressMutex_);
                if (pendingProgress_ >= 0 || !pendingStatus_.empty()) {
                    progressScheduled_ = true;
                    PostMessageW(hwnd_, WM_APP_INVOKE_PROGRESS, 0, 0);
                }
            }
            return 0;
        }
        case WM_APP_KIT_DONE: {
            kitDownloading_ = false;
            SetStartButtonEnabled(true);
            RefreshBanner();
            if (wp != 0 && MdmKitInstaller::KitLooksReady(paths_.Dir()))
                ApplyProgressUi(0, L"Ready - connect a device", true);
            else if (wp == 0)
                ApplyProgressUi(0, L"Initialization failed - click Start to retry", true);
            else
                ApplyProgressUi(0, L"Ready - connect a device", true);
            TriggerDeviceRefreshAsync(true);
            return 0;
        }
        case WM_APP_STEP1_PROMPT: {
            auto* text = reinterpret_cast<std::wstring*>(lp);
            int r = IDCANCEL;
            if (text) {
                r = ShowStep1MessageBox(*text);
                delete text;
            }
            return r;
        }
        case WM_APP_OP_COMPLETE: {
            busy_ = false;
            KillTimer(hwnd_, kTimerProgress);
            SetTimer(hwnd_, kTimerPoll, kPollMs, nullptr);
            SetStartButtonEnabled(true);
            if (cancelRequested_) {
                lastErrorStatus_.clear();
                statusIsError_ = false;
                SetProgress(0, L"Stopped & cleaned by user");
            } else if (step2Done_ && step3Done_) {
                lastErrorStatus_.clear();
                statusIsError_ = false;
                const std::wstring doneStatus =
                    serviceMode_ == ServiceMode::HiddenMdm
                        ? L"MDM Bypass completed!"
                        : (serviceMode_ == ServiceMode::HiddenIos27
                               ? L"Hidden iOS 27+ completed!"
                               : L"Hidden iOS 18 - 26 completed!");
                SetProgress(100, doneStatus.c_str());
            } else if (!lastErrorStatus_.empty()) {
                SetProgress(step1Done_ ? 75 : 0, lastErrorStatus_.c_str());
            } else if (step1Done_) {
                SetProgress(75, L"Click Start Now to finish");
            } else {
                SetProgress(0, L"Ready - click Start Now to retry");
            }
            RefreshBanner();
            TriggerDeviceRefreshAsync(true);
            UpdateStepperVisuals();
            LayoutUi();
            return 0;
        }
        case WM_APP_FINISH_POPUP: {
            busy_ = false;
            LayoutUi();
            lastErrorStatus_.clear();
            statusIsError_ = false;
            const std::wstring doneStatus =
                serviceMode_ == ServiceMode::HiddenMdm
                    ? L"MDM Bypass completed!"
                    : (serviceMode_ == ServiceMode::HiddenIos27
                           ? L"Hidden iOS 27+ completed!"
                           : L"Hidden iOS 18 - 26 completed!");
            SetProgress(100, doneStatus.c_str());
            RefreshBanner();
            DeviceSnapshot snap = runSnap_.value_or(lastSnap_.value_or(DeviceSnapshot{}));
            std::wstring dlgHeading;
            std::wstring dlgBody;
            if (serviceMode_ == ServiceMode::HiddenMdm) {
                TelegramNotify::NotifyMdmSuccess(snap);
                dlgHeading = L"MDM Bypass Completed";
                dlgBody = L"MDM profile bypassed successfully.\r\nKeep Wi-Fi OFF until Setup Assistant finishes.";
            } else {
                const std::wstring opts = lastCompletedSummary_.empty() ? SelectedHideSummary() : lastCompletedSummary_;
                dlgHeading = (serviceMode_ == ServiceMode::HiddenIos27) ? L"Hidden iOS 27+ Completed"
                                                                        : L"Hidden iOS 18 - 26 Completed";
                dlgBody = (opts.empty() ? L"Configuration applied successfully."
                                        : (L"Applied: " + opts + L".")) +
                          std::wstring(L"\r\nDevice is restarting to apply changes.");
            }
            VToolDialog::ShowSuccessForm(hwnd_, snap.friendlyModelName, snap.productVersion,
                                         WinUtil::Trim(snap.serialNumber), dlgHeading, dlgBody);
            return 0;
        }
        case WM_APP_STATUS_ERROR: {
            auto* text = reinterpret_cast<std::wstring*>(lp);
            if (text) {
                lastErrorStatus_ = *text;
                statusText_ = lastErrorStatus_;
                statusIsError_ = true;
                delete text;
                RedrawUi();
            }
            return 0;
        }
        case WM_APP_AUTOSIGN_FLOW: {
            auto* snap = reinterpret_cast<autosign::FlowSnapshot*>(lp);
            if (snap) {
                if (snap->stage == autosign::SignStage::Done) {
                    lastErrorStatus_.clear();
                    statusIsError_ = false;
                    appInstallDone_ = true;
                    ApplyProgressUi(100, L"VTool USB app installed! Trust profile, open app, then Start Now", true);
                    RefreshBanner();
                    RefreshActionButtons();
                    LayoutUi();
                } else if (snap->stage == autosign::SignStage::Error) {
                    appInstallDone_ = false;
                    lastErrorStatus_ = snap->error_detail.empty() ? snap->title : snap->error_detail;
                    statusText_ = lastErrorStatus_;
                    statusIsError_ = true;
                    ApplyProgressUi(0, statusText_, true);
                    RefreshBanner();
                    RefreshActionButtons();
                    LayoutUi();
                } else {
                    std::wstring flowMsg = snap->title;
                    if (!snap->subtitle.empty()) flowMsg += L" - " + snap->subtitle;
                    ApplyProgressUi(snap->progress, flowMsg, true);
                }
                delete snap;
            }
            return 0;
        }
        case WM_APP_UPDATE_NOTICE: {
            auto* upd = reinterpret_cast<AutoUpdater::ExeUpdateInfo*>(lp);
            if (upd) {
                updateRequired_ = true;
                updateBanner_ = L"Update v" + upd->latestVersion + L" required";
                RefreshBanner();
                RefreshActionButtons();

                const bool yes = VToolDialog::ShowUpdatePrompt(hwnd_, VToolApp::Version, upd->latestVersion,
                                                               !upd->downloadUrl.empty());
                if (!yes) {
                    delete upd;
                    PostMessageW(hwnd_, WM_CLOSE, 0, 0);
                    return 0;
                }
                if (upd->downloadUrl.empty()) {
                    updateBanner_ = L"New version v" + upd->latestVersion + L" available";
                    RefreshBanner();
                    delete upd;
                    return 0;
                }

                updateBanner_ = L"Updating to v" + upd->latestVersion + L"...";
                RefreshBanner();
                InvokeProgress(10, L"Downloading update...");
                const std::wstring dlUrl = upd->downloadUrl;
                const std::wstring sha = upd->expectedSha256;
                const std::wstring ver = upd->latestVersion;
                delete upd;

                std::thread([this, dlUrl, sha, ver]() {
                    if (AutoUpdater::DownloadAndApplyExeUpdate(
                            dlUrl, sha, [this](int pct, const std::wstring& st) { InvokeProgress(pct, st); })) {
                        if (hwnd_) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
                    } else {
                        if (hwnd_) {
                            auto* err = new std::wstring(L"Update v" + ver + L" failed - check internet");
                            PostMessageW(hwnd_, WM_APP_STATUS_ERROR, 0, reinterpret_cast<LPARAM>(err));
                        }
                    }
                }).detach();
            }
            return 0;
        }
        case WM_CLOSE:
            cancelRequested_ = true;
            KillRunningScript();
            KillLingeringRestoreTools();
            DestroyWindow(hwnd_);
            return 0;
        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
            mmi->ptMinTrackSize.x = 780;
            mmi->ptMinTrackSize.y = 500;
            return 0;
        }
        case WM_KEYDOWN:
            if (wp == VK_F5) {
                TriggerDeviceRefreshAsync(true);
                return 0;
            }
            break;
        case WM_DESTROY:
            cancelRequested_ = true;
            StopTimers();
            KillRunningScript();
            KillLingeringRestoreTools();
            if (worker_.joinable()) {
                try {
                    worker_.join();
                } catch (...) {
                }
            }
            PostQuitMessage(0);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

void MainWindow::DrawAnimatedLogo(Gdiplus::Graphics& g, float x, float y, float scale) {
    using Clock = std::chrono::steady_clock;
    const float t = std::chrono::duration<float>(Clock::now() - animStart_).count();

    auto state = g.Save();
    g.TranslateTransform(x, y);
    g.ScaleTransform(scale, scale);

    // 1. Pulsing ambient energy aura behind Winged-V (3.6s cycle)
    const float breathPhase = (std::sinf(t * (2.0f * 3.14159265f / 3.6f) - 1.5707963f) + 1.0f) * 0.5f;
    const float auraScale = 0.94f + 0.14f * breathPhase;
    const BYTE auraAlpha = static_cast<BYTE>(65 + 75 * breathPhase);
    {
        Gdiplus::GraphicsPath auraPath;
        const float rx = 28.0f * auraScale;
        const float ry = 25.0f * auraScale;
        auraPath.AddEllipse(32.0f - rx, 34.0f - ry, rx * 2.0f, ry * 2.0f);
        Gdiplus::PathGradientBrush pgb(&auraPath);
        pgb.SetCenterPoint(Gdiplus::PointF(32.0f, 34.0f));
        pgb.SetCenterColor(Gdiplus::Color(auraAlpha, 255, 94, 26));
        Gdiplus::Color surr[1] = {Gdiplus::Color(0, 6, 182, 212)};
        INT cnt = 1;
        pgb.SetSurroundColors(surr, &cnt);
        g.FillPath(&pgb, &auraPath);
    }

    // 2. Floating / breathing Winged-V emblem + sweeping gloss sheen (4.4s cycle)
    if (logoBitmap_) {
        const float floatY = -1.4f * breathPhase;
        const float iconScale = 1.0f + 0.038f * breathPhase;
        const float iw = 56.0f * iconScale;
        const float ih = 45.0f * iconScale;
        const float ix = 31.0f - iw * 0.5f;
        const float iy = 33.0f - ih * 0.5f + floatY;
        g.DrawImage(logoBitmap_.get(), Gdiplus::RectF(ix, iy, iw, ih));

        const float sheenCycle = std::fmod(t, 4.4f) / 4.4f;
        if (sheenCycle < 0.35f) {
            const float u = sheenCycle / 0.35f;
            const float sx = -24.0f + 110.0f * u;
            auto clipSt = g.Save();
            g.SetClip(Gdiplus::RectF(2.0f, 4.0f, 58.0f, 58.0f));
            Gdiplus::PointF poly[4] = {
                {sx, 4.0f}, {sx + 16.0f, 4.0f}, {sx - 4.0f, 62.0f}, {sx - 20.0f, 62.0f}
            };
            Gdiplus::LinearGradientBrush sheenBr(Gdiplus::PointF(sx - 10.0f, 4.0f), Gdiplus::PointF(sx + 16.0f, 16.0f),
                                                 Gdiplus::Color(0, 255, 255, 255), Gdiplus::Color(125, 255, 255, 255));
            g.FillPolygon(&sheenBr, poly, 4);
            g.Restore(clipSt);
        }
    }

    // 3. Slanted connector dash (Orange -> Cyan)
    {
        Gdiplus::PointF dash[4] = {{57.5f, 24.5f}, {68.5f, 24.5f}, {67.2f, 29.5f}, {56.2f, 29.5f}};
        Gdiplus::LinearGradientBrush dashBr(Gdiplus::PointF(56.0f, 24.0f), Gdiplus::PointF(69.0f, 29.5f),
                                            Gdiplus::Color(255, 249, 115, 22), Gdiplus::Color(255, 34, 211, 238));
        g.FillPolygon(&dashBr, dash, 4);
    }

    // 4. Bold italic "Tool" wordmark with subtle shimmer
    {
        const float shim = (std::sinf(t * (2.0f * 3.14159265f / 5.2f)) + 1.0f) * 0.5f;
        Gdiplus::Font fWord(L"Segoe UI", 24.5f, Gdiplus::FontStyleBoldItalic, Gdiplus::UnitPixel);
        Gdiplus::LinearGradientBrush wordBr(
            Gdiplus::PointF(68.0f + shim * 36.0f, 10.0f), Gdiplus::PointF(152.0f, 38.0f),
            Gdiplus::Color(255, 15, 23, 42), Gdiplus::Color(255, 14, 116, 144));
        g.DrawString(L"Tool", -1, &fWord, Gdiplus::PointF(68.0f, 9.0f), &wordBr);
    }

    // 5. Chamfered cyan-to-blue "PRO" badge with sweeping gloss sheen
    {
        Gdiplus::PointF proPoly[4] = {{152.0f, 11.0f}, {209.0f, 11.0f}, {204.0f, 33.0f}, {147.0f, 33.0f}};
        Gdiplus::LinearGradientBrush proBr(Gdiplus::PointF(147.0f, 11.0f), Gdiplus::PointF(209.0f, 33.0f),
                                           Gdiplus::Color(255, 34, 211, 238), Gdiplus::Color(255, 37, 99, 235));
        g.FillPolygon(&proBr, proPoly, 4);

        const float proCycle = std::fmod(t + 0.4f, 4.4f) / 4.4f;
        if (proCycle < 0.32f) {
            const float u = proCycle / 0.32f;
            const float sx = 134.0f + 95.0f * u;
            Gdiplus::GraphicsPath clipPath;
            clipPath.AddPolygon(proPoly, 4);
            auto clipSt = g.Save();
            g.SetClip(&clipPath);
            Gdiplus::PointF sPoly[4] = {
                {sx, 9.0f}, {sx + 14.0f, 9.0f}, {sx + 4.0f, 35.0f}, {sx - 10.0f, 35.0f}
            };
            Gdiplus::SolidBrush sBr(Gdiplus::Color(115, 255, 255, 255));
            g.FillPolygon(&sBr, sPoly, 4);
            g.Restore(clipSt);
        }

        Gdiplus::Font fPro(L"Segoe UI", 13.0f, Gdiplus::FontStyleBoldItalic, Gdiplus::UnitPixel);
        Gdiplus::SolidBrush bWhite(Gdiplus::Color(255, 255, 255, 255));
        Gdiplus::StringFormat fmtC;
        fmtC.SetAlignment(Gdiplus::StringAlignmentCenter);
        fmtC.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        g.DrawString(L"PRO", -1, &fPro, Gdiplus::RectF(147.0f, 11.0f, 62.0f, 22.0f), &fmtC, &bWhite);
    }

    // 6. Flowing cyan-to-orange kinetic energy bar + gliding dot (4.6s cycle)
    {
        const float barPhase = (std::sinf(t * (2.0f * 3.14159265f / 4.6f) - 1.5707963f) + 1.0f) * 0.5f;
        Gdiplus::LinearGradientBrush barBr(
            Gdiplus::PointF(57.0f, 43.0f), Gdiplus::PointF(208.0f, 43.0f),
            Gdiplus::Color(255, 34, 211, 238), Gdiplus::Color(255, 249, 115, 22));
        Gdiplus::Rect barR(57, 42, 150, 4);
        std::unique_ptr<Gdiplus::GraphicsPath> bp(RoundedRect(barR, 2));
        g.FillPath(&barBr, bp.get());

        const float dotX = 59.0f + 146.0f * barPhase;
        const BYTE r = static_cast<BYTE>(103 + (253 - 103) * barPhase);
        const BYTE gr = static_cast<BYTE>(232 + (186 - 232) * barPhase);
        const BYTE b = static_cast<BYTE>(249 + (116 - 249) * barPhase);
        Gdiplus::SolidBrush glowBr(Gdiplus::Color(90, r, gr, b));
        Gdiplus::SolidBrush dotBr(Gdiplus::Color(255, r, gr, b));
        g.FillEllipse(&glowBr, dotX - 5.0f, 44.0f - 5.0f, 10.0f, 10.0f);
        g.FillEllipse(&dotBr, dotX - 2.6f, 44.0f - 2.6f, 5.2f, 5.2f);
    }

    // 7. Subtle slogan
    {
        Gdiplus::Font fSlogan(L"Segoe UI", 8.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::SolidBrush bSlogan(Gdiplus::Color(255, 100, 116, 139));
        g.DrawString(L"PRO SOFTWARE SUITE", -1, &fSlogan, Gdiplus::PointF(58.0f, 51.0f), &bSlogan);
    }

    g.Restore(state);
}

void MainWindow::PaintAll(HDC hdc, const RECT& client) {
    const int w = client.right;
    const int h = client.bottom;
    const int bodyH = h - kBottomBarH;

    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
    g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);

    Gdiplus::Font fTitle(L"Segoe UI", 11.2f, Gdiplus::FontStyleBold);
    Gdiplus::Font fSub(L"Segoe UI", 8.4f, Gdiplus::FontStyleRegular);
    Gdiplus::Font fSecHdr(L"Segoe UI Semibold", 7.8f, Gdiplus::FontStyleBold);
    Gdiplus::Font fRowCap(L"Segoe UI", 8.6f, Gdiplus::FontStyleRegular);
    Gdiplus::Font fRowVal(L"Segoe UI Semibold", 8.8f, Gdiplus::FontStyleBold);
    Gdiplus::Font fPill(L"Segoe UI Semibold", 8.0f, Gdiplus::FontStyleBold);

    Gdiplus::SolidBrush bPrimary(Gdiplus::Color(255, 15, 23, 42));
    Gdiplus::SolidBrush bSecondary(Gdiplus::Color(255, 71, 85, 105));
    Gdiplus::SolidBrush bMuted(Gdiplus::Color(255, 100, 116, 139));
    Gdiplus::Pen sepPen(Theme::ToGdi(Theme::CardBorder()), 1.0f);

    Gdiplus::StringFormat fmtLeft, fmtRight, fmtCenter;
    fmtLeft.SetAlignment(Gdiplus::StringAlignmentNear);
    fmtLeft.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    fmtLeft.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    fmtLeft.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    fmtRight.SetAlignment(Gdiplus::StringAlignmentFar);
    fmtRight.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    fmtRight.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    fmtRight.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    fmtCenter.SetAlignment(Gdiplus::StringAlignmentCenter);
    fmtCenter.SetLineAlignment(Gdiplus::StringAlignmentCenter);

    // 1. Right Workspace Background (#F3F5FA)
    Gdiplus::SolidBrush bgBrush(Theme::ToGdi(Theme::Bg()));
    g.FillRectangle(&bgBrush, 0, 0, w, h);

    // 2. Crisp Light Left Sidebar (#FFFFFF)
    Gdiplus::SolidBrush sideBrush(Theme::ToGdi(Theme::CardBg()));
    g.FillRectangle(&sideBrush, 0, 0, kSidebarW, bodyH);
    g.DrawLine(&sepPen, kSidebarW, 0, kSidebarW, bodyH);

    // Sidebar Top: Animated V-Tool Pro Logo
    DrawAnimatedLogo(g, 14.0f, 8.0f, 0.72f);
    g.DrawLine(&sepPen, 14, 62, kSidebarW - 14, 62);

    // Sidebar Section: SERVICES (3 vertical light menu cards)
    g.DrawString(L"SERVICES", -1, &fSecHdr, Gdiplus::PointF(16.0f, 74.0f), &bMuted);

    const bool isRunning = busy_.load() || autosign::Manager::Instance().IsBusy();
    const float animT = std::chrono::duration<float>(std::chrono::steady_clock::now() - animStart_).count();
    const float pulse = (std::sinf(animT * 4.5f) + 1.0f) * 0.5f;

    const COLORREF softTints[3] = {RGB(239, 246, 255), RGB(245, 243, 255), RGB(255, 247, 237)};
    const wchar_t* shortSubs[3] = {L"iOS 18.0 - 26.x \x00B7 Direct USB", L"Up to iOS 27.3.1 \x00B7 App Sync",
                                   L"Up to iOS 27.3.1 \x00B7 Direct USB"};

    const int sRowH = 54;
    const int sGap = 8;
    for (int i = 0; i < 3; ++i) {
        const int sx = 12;
        const int sy = 96 + i * (sRowH + sGap);
        const int sw = kSidebarW - 24;
        serviceRowRects_[i] = RECT{sx, sy, sx + sw, sy + sRowH};
        const bool active = menuChosen_ && (static_cast<int>(serviceMode_) == i);

        Gdiplus::Rect rowR(sx, sy, sw - 1, sRowH - 1);
        FillRounded(g, rowR, 9, active ? softTints[i] : Theme::CardBgLight());
        if (active) {
            if (isRunning) {
                const BYTE glowAlpha = static_cast<BYTE>(70 + 110 * pulse);
                Gdiplus::Color ac = Theme::ToGdi(kServiceCards[i].accent);
                Gdiplus::Pen glowPen(Gdiplus::Color(glowAlpha, ac.GetR(), ac.GetG(), ac.GetB()), 2.8f);
                std::unique_ptr<Gdiplus::GraphicsPath> gp(RoundedRect(rowR, 9));
                g.DrawPath(&glowPen, gp.get());
            }
            StrokeRounded(g, rowR, 9, kServiceCards[i].accent, 1.3f);
            Gdiplus::Rect barR(sx + 2, sy + 10, 3, sRowH - 20);
            FillRounded(g, barR, 2, kServiceCards[i].accent);
        } else {
            StrokeRounded(g, rowR, 9, Theme::CardBorder());
        }

        if (active && isRunning) {
            Gdiplus::Color ac = Theme::ToGdi(kServiceCards[i].accent);
            const float ringR = 4.5f + 4.0f * pulse;
            const BYTE ringA = static_cast<BYTE>(150 * (1.0f - pulse));
            Gdiplus::Pen ringPen(Gdiplus::Color(ringA, ac.GetR(), ac.GetG(), ac.GetB()), 1.6f);
            g.DrawEllipse(&ringPen, (float)(sx + 16) - ringR, (float)(sy + sRowH * 0.5f) - ringR, ringR * 2.0f,
                          ringR * 2.0f);
        }
        Gdiplus::SolidBrush dotBr(Theme::ToGdi(active ? kServiceCards[i].accent : Theme::TextMuted()));
        g.FillEllipse(&dotBr, sx + 12, sy + (sRowH - 8) / 2, 8, 8);

        g.DrawString(kServiceCards[i].title, -1, &fRowVal, Gdiplus::PointF((float)(sx + 26), (float)(sy + 10)),
                     &bPrimary);
        g.DrawString(shortSubs[i], -1, &fSub, Gdiplus::PointF((float)(sx + 26), (float)(sy + 28)), &bSecondary);
    }

    // 3. Right Main Top Bar
    const int curIdx = static_cast<int>(serviceMode_);
    g.FillRectangle(&sideBrush, kSidebarW + 1, 0, w - kSidebarW - 1, kHeaderH);
    g.DrawLine(&sepPen, kSidebarW + 1, kHeaderH - 1, w, kHeaderH - 1);

    const int rightX = kSidebarW + 16;
    const int rightW = std::max(340, w - rightX - 16);
    const std::wstring hdrSub = std::wstring(kServiceCards[curIdx].title) + L"  ·  " + kServiceCards[curIdx].desc;
    g.DrawString(VToolApp::DisplayName, -1, &fTitle, Gdiplus::PointF((float)rightX, 8.0f), &bPrimary);
    g.DrawString(hdrSub.c_str(), -1, &fSub, Gdiplus::PointF((float)rightX, 28.0f), &bSecondary);

    // Top-right USB connection status pill
    {
        const int pillW = 116, pillH = 24;
        const int pillX = rightX + rightW - pillW;
        const int pillY = (kHeaderH - pillH) / 2;
        Gdiplus::Rect pillR(pillX, pillY, pillW, pillH);
        FillRounded(g, pillR, 12, deviceConnected_ ? Theme::BannerOkBg() : Theme::CardBgLight());
        StrokeRounded(g, pillR, 12, deviceConnected_ ? Theme::BannerOkBorder() : Theme::CardBorder());
        Gdiplus::SolidBrush pDot(Theme::ToGdi(deviceConnected_ ? Theme::Green() : Theme::TextMuted()));
        g.FillEllipse(&pDot, pillX + 10, pillY + 8, 8, 8);
        Gdiplus::SolidBrush pTxt(Theme::ToGdi(deviceConnected_ ? Theme::BannerOkText() : Theme::TextSecondary()));
        g.DrawString(deviceConnected_ ? L"USB Connected" : L"Waiting USB", -1, &fPill,
                     Gdiplus::RectF((float)(pillX + 22), (float)pillY, (float)(pillW - 28), (float)pillH), &fmtLeft,
                     &pTxt);
    }

    // 4. Right Workspace: Device Details Card (auto-fills available vertical space)
    const int btnH = 42;
    const int btnY = bodyH - 16 - btnH;
    const int bannerH = 32;
    const int bannerY = btnY - 10 - bannerH;
    const int progY = bannerY - 12 - 6;
    const int statusY = progY - 20;

    const int devCardY = kHeaderH + 12;
    const bool showHideOpts =
        (serviceMode_ == ServiceMode::HiddenIos18_26 || serviceMode_ == ServiceMode::HiddenIos27);
    const int optsReserve = showHideOpts ? 72 : 0;
    const int devCardH = std::max(156, statusY - 14 - optsReserve - devCardY);
    Gdiplus::Rect devCard(rightX, devCardY, rightW - 1, devCardH - 1);
    FillRounded(g, devCard, 12, Theme::CardBg());
    StrokeRounded(g, devCard, 12, Theme::CardBorder());

    const int phoneAreaW = std::min(184, std::max(148, devCardH - 16));
    if (phoneBitmap_) {
        const float imgW = (float)phoneBitmap_->GetWidth();
        const float imgH = (float)phoneBitmap_->GetHeight();
        const float scale = std::min((float)(phoneAreaW - 28) / std::max(1.0f, imgW),
                                     (float)(devCardH - 24) / std::max(1.0f, imgH));
        const int drawW = std::max(24, (int)(imgW * scale));
        const int drawH = std::max(24, (int)(imgH * scale));
        const int drawX = rightX + (phoneAreaW - drawW) / 2;
        const int drawY = devCardY + (devCardH - drawH) / 2;
        g.DrawImage(phoneBitmap_.get(), drawX, drawY, drawW, drawH);
    }
    g.DrawLine(&sepPen, rightX + phoneAreaW, devCardY + 14, rightX + phoneAreaW, devCardY + devCardH - 14);

    // 1-Column x 6-Row Spec List
    const int listX = rightX + phoneAreaW + 14;
    const int listW = rightW - phoneAreaW - 28;
    const int rowH = (devCardH - 18) / 6;
    const wchar_t* captions[6] = {L"Model", L"iOS", L"IMEI", L"Serial", L"ECID", L"Status"};
    const std::wstring values[6] = {valModel_, valIos_, valImei_, valSerial_, valEcid_, valStatus_};

    for (int r = 0; r < 6; ++r) {
        const int ry = devCardY + 9 + r * rowH;
        if (r > 0) {
            g.DrawLine(&sepPen, listX, ry, listX + listW, ry);
        }
        g.DrawString(captions[r], -1, &fRowCap, Gdiplus::RectF((float)listX, (float)ry, 70.0f, (float)rowH), &fmtLeft,
                     &bSecondary);
        const int rPad = (r == 3) ? 28 : 0;
        Gdiplus::SolidBrush valBr(Theme::ToGdi(
            (r == 5 && deviceConnected_) ? Theme::Green()
            : (r == 3 && serialOutcome_.has_value()) ? (serialOk_ ? Theme::Green() : Theme::Rose())
                                                     : Theme::TextPrimary()));
        g.DrawString(values[r].c_str(), -1, &fRowVal,
                     Gdiplus::RectF((float)(listX + 70), (float)ry, (float)(listW - 70 - rPad), (float)rowH), &fmtRight,
                     &valBr);
    }

    // 5. Hide Options (3x2 pills when Hidden iOS 18-26 or Hidden iOS 27+ is active)
    if (showHideOpts) {
        const int optTop = devCardY + devCardH + 10;
        const int optsH = 60;
        const int colGap = 8;
        const int rowGap = 8;
        const int oColW = (rightW - colGap * 2) / 3;
        const int optRowH = (optsH - rowGap) / 2;
        Gdiplus::Font fOpt(L"Segoe UI Semibold", 8.2f, Gdiplus::FontStyleBold);
        for (int i = 0; i < 6; ++i) {
            const int col = i % 3;
            const int row = i / 3;
            const int ox = rightX + col * (oColW + colGap);
            const int oy = optTop + row * (optRowH + rowGap);
            hideOptRects_[i] = RECT{ox, oy, ox + oColW, oy + optRowH};
            const bool locked = IsSerialLocked();
            const bool on = !locked && hideTweaks_[i];
            Gdiplus::Rect oR(ox, oy, oColW - 1, optRowH - 1);
            FillRounded(g, oR, 8, locked ? Theme::BtnFace() : (on ? Theme::BannerOkBg() : Theme::CardBg()));
            StrokeRounded(g, oR, 8, on ? Theme::BannerOkBorder() : Theme::CardBorder());
            Gdiplus::SolidBrush oDot(Theme::ToGdi(on ? Theme::Green() : Theme::TextMuted()));
            g.FillEllipse(&oDot, ox + 10, oy + (optRowH - 7) / 2, 7, 7);
            Gdiplus::SolidBrush oTxt(Theme::ToGdi(locked ? Theme::TextMuted() : (on ? Theme::BannerOkText() : Theme::TextSecondary())));
            g.DrawString(kHideOptTitles[i], -1, &fOpt,
                         Gdiplus::RectF((float)(ox + 22), (float)oy, (float)(oColW - 26), (float)optRowH), &fmtLeft,
                         &oTxt);
        }
    } else {
        for (int i = 0; i < 6; ++i) hideOptRects_[i] = RECT{};
    }

    // 6. Bottom Progress, Banner & Action Row
    const int rX = rightX;
    const int rW = rightW;

    const std::wstring curStatus =
        statusText_.empty() ? (busy_.load() ? kProcessingStatus : L"Waiting for device...") : statusText_;
    Gdiplus::SolidBrush bStatusErr(Theme::ToGdi(Theme::BannerErrText()));
    g.DrawString(curStatus.c_str(), -1, &fRowCap,
                 Gdiplus::RectF((float)rX, (float)statusY, (float)(rW - 50), 18.0f), &fmtLeft,
                 statusIsError_ ? &bStatusErr : &bSecondary);
    wchar_t pctBuf[16];
    swprintf_s(pctBuf, L"%d%%", progressValue_);
    g.DrawString(pctBuf, -1, &fRowVal,
                 Gdiplus::RectF((float)(rX + rW - 48), (float)statusY, 48.0f, 18.0f), &fmtRight, &bPrimary);

    Gdiplus::Rect track(rX, progY, rW - 1, 6);
    FillRounded(g, track, 3, Theme::Track());
    const int fillW = static_cast<int>((rW - 1) * std::clamp(progressValue_, 0, 100) / 100.0);
    if (fillW > 0) {
        Gdiplus::Rect fill(rX, progY, std::max(6, fillW), 6);
        FillRoundedGradient(g, fill, 3, Gdiplus::Color(255, 255, 107, 26), Gdiplus::Color(255, 230, 57, 70));
        if (isRunning && fill.Width > 16) {
            const float u = std::fmod(animT * 0.9f, 1.0f);
            const float sx = (float)fill.X + (float)(fill.Width - 18) * u;
            Gdiplus::LinearGradientBrush sheenBr(
                Gdiplus::PointF(sx, (float)progY), Gdiplus::PointF(sx + 18.0f, (float)progY),
                Gdiplus::Color(0, 255, 255, 255), Gdiplus::Color(160, 255, 255, 255));
            g.FillRectangle(&sheenBr, sx, (float)progY, 18.0f, 6.0f);
        }
    }

    bannerCopyRect_ = RECT{};
    if (bannerKind_ != BannerKind::None && !bannerText_.empty()) {
        COLORREF bBg = Theme::BannerInfoBg(), bBr = Theme::BannerInfoBorder(), bFg = Theme::BannerInfoText();
        if (bannerKind_ == BannerKind::Error) {
            bBg = Theme::BannerErrBg();
            bBr = Theme::BannerErrBorder();
            bFg = Theme::BannerErrText();
        } else if (bannerKind_ == BannerKind::Success) {
            bBg = Theme::BannerOkBg();
            bBr = Theme::BannerOkBorder();
            bFg = Theme::BannerOkText();
        }
        Gdiplus::Rect bRect(rX, bannerY, rW - 1, bannerH - 1);
        FillRounded(g, bRect, 8, bBg);
        StrokeRounded(g, bRect, 8, bBr);

        const bool showCopyBtn = IsSerialLocked() && DisplayValue(valSerial_) != L"-";
        const int copyBtnW = showCopyBtn ? 82 : 0;
        const int textW = rW - 24 - (showCopyBtn ? (copyBtnW + 8) : 0);
        Gdiplus::SolidBrush bFgBrush(Theme::ToGdi(bFg));
        g.DrawString(bannerText_.c_str(), -1, &fSub,
                     Gdiplus::RectF((float)(rX + 12), (float)bannerY, (float)std::max(40, textW), (float)bannerH),
                     &fmtLeft, &bFgBrush);

        if (showCopyBtn) {
            const int cbX = rX + rW - 8 - copyBtnW;
            const int cbY = bannerY + (bannerH - 22) / 2;
            bannerCopyRect_ = RECT{cbX, cbY, cbX + copyBtnW, cbY + 22};
            Gdiplus::Rect cbRect(cbX, cbY, copyBtnW, 22);
            FillRounded(g, cbRect, 6, Theme::CardBg());
            StrokeRounded(g, cbRect, 6, Theme::BannerErrBorder());
            Gdiplus::Font fCopy(L"Segoe UI Semibold", 8.0f, Gdiplus::FontStyleBold);
            g.DrawString(L"Copy SN", -1, &fCopy,
                         Gdiplus::RectF((float)cbX, (float)cbY, (float)copyBtnW, 22.0f), &fmtCenter, &bFgBrush);
        }
    }

    // 3b. License Gate Overlay Mask (covers main workspace until SN is verified)
    maskCopyRect_ = RECT{};
    maskCheckRect_ = RECT{};
    for (int i = 0; i < 3; ++i) menuPickerRects_[i] = RECT{};
    if (ShouldShowLicenseMask()) {
        Gdiplus::SolidBrush veilBr(Gdiplus::Color(255, 241, 245, 249));
        g.FillRectangle(&veilBr, 0, 0, w, bodyH);

        const int cardW = std::min(460, w - 48);
        const bool hasSerialActions = deviceConnected_ && DisplayValue(valSerial_) != L"-";
        const int cardH = hasSerialActions ? 276 : 244;
        const int cardX = (w - cardW) / 2;
        const int cardY = std::max(16, (bodyH - cardH) / 2);
        Gdiplus::Rect gateR(cardX, cardY, cardW, cardH);
        FillRounded(g, gateR, 16, Theme::CardBg());
        StrokeRounded(g, gateR, 16, Theme::CardBorder());

        DrawAnimatedLogo(g, (float)(cardX + 20), (float)(cardY + 14), 0.62f);

        const bool isChecking = deviceConnected_ && (serialChecking_.load() || !serialOutcome_.has_value());
        const bool isNetErr = deviceConnected_ && serialOutcome_ == SerialCheckOutcome::NetworkError;
        const COLORREF pillFg = !deviceConnected_ ? Theme::Blue()
                              : isChecking        ? Theme::Amber()
                                                  : Theme::Rose();
        const COLORREF pillBg = !deviceConnected_ ? Theme::BannerInfoBg()
                              : isChecking        ? Theme::BadgePendingBg()
                                                  : Theme::BannerErrBg();
        const wchar_t* pillTxt = !deviceConnected_ ? L"WAITING USB"
                               : isChecking        ? L"CHECKING..."
                               : isNetErr          ? L"OFFLINE"
                                                   : L"UNREGISTERED";
        const int pW = 116, pH = 26;
        const int pX = cardX + cardW - 20 - pW;
        const int pY = cardY + 19;
        FillRounded(g, Gdiplus::Rect(pX, pY, pW, pH), 13, pillBg);
        Gdiplus::SolidBrush pDotBr(Theme::ToGdi(pillFg));
        g.FillEllipse(&pDotBr, pX + 11, pY + 9, 7, 7);
        Gdiplus::SolidBrush pFgBr(Theme::ToGdi(pillFg));
        Gdiplus::Font fGatePill(L"Segoe UI Semibold", 8.0f, Gdiplus::FontStyleBold);
        g.DrawString(pillTxt, -1, &fGatePill, Gdiplus::RectF((float)(pX + 16), (float)pY, (float)(pW - 20), (float)pH),
                     &fmtCenter, &pFgBr);

        g.DrawLine(&sepPen, cardX + 20, cardY + 62, cardX + cardW - 20, cardY + 62);

        Gdiplus::Font fGateHead(L"Segoe UI Semibold", 11.8f, Gdiplus::FontStyleBold);
        const std::wstring devSummary =
            deviceConnected_ ? (valModel_ + L"  \x2022  iOS " + valIos_) : L"Connect Apple Device";
        g.DrawString(devSummary.c_str(), -1, &fGateHead,
                     Gdiplus::RectF((float)(cardX + 20), (float)(cardY + 74), (float)(cardW - 40), 26.0f), &fmtCenter,
                     &bPrimary);

        const std::wstring gateMsg =
            !deviceConnected_ ? L"Plug in your device via USB cable and tap Trust on screen."
            : isChecking      ? L"Verifying device Serial license with server..."
            : isNetErr        ? L"Unable to reach license server. Check internet and retry."
                              : L"Device is not registered yet. Copy Serial below to activate.";
        Gdiplus::SolidBrush msgBr(Theme::ToGdi((!deviceConnected_ || isChecking) ? Theme::TextSecondary() : Theme::BannerErrText()));
        g.DrawString(gateMsg.c_str(), -1, &fSub,
                     Gdiplus::RectF((float)(cardX + 24), (float)(cardY + 102), (float)(cardW - 48), 22.0f), &fmtCenter,
                     &msgBr);

        // Serial / Waiting Status Box
        const int snBoxX = cardX + 28;
        const int snBoxY = cardY + 136;
        const int snBoxW = cardW - 56;
        const int snBoxH = 46;
        FillRounded(g, Gdiplus::Rect(snBoxX, snBoxY, snBoxW, snBoxH), 10,
                    deviceConnected_ ? Theme::CardBgLight() : Theme::BannerInfoBg());
        StrokeRounded(g, Gdiplus::Rect(snBoxX, snBoxY, snBoxW, snBoxH), 10,
                      deviceConnected_ ? Theme::CardBorder() : Theme::BannerInfoBorder());
        if (deviceConnected_) {
            Gdiplus::Font fSnMono(L"Consolas", 13.5f, Gdiplus::FontStyleBold);
            const std::wstring snShow = DisplayValue(valSerial_);
            g.DrawString(snShow.c_str(), -1, &fSnMono,
                         Gdiplus::RectF((float)snBoxX, (float)snBoxY, (float)snBoxW, (float)snBoxH), &fmtCenter,
                         &bPrimary);
        } else {
            const int dotCount = (static_cast<int>(animT * 2.0f) % 3) + 1;
            std::wstring waitTxt = L"Waiting for USB device";
            waitTxt.append(dotCount, L'.');
            Gdiplus::Font fWait(L"Segoe UI Semibold", 9.6f, Gdiplus::FontStyleBold);
            Gdiplus::SolidBrush waitBr(Theme::ToGdi(Theme::BannerInfoText()));
            g.DrawString(waitTxt.c_str(), -1, &fWait,
                         Gdiplus::RectF((float)snBoxX, (float)snBoxY, (float)snBoxW, (float)snBoxH), &fmtCenter,
                         &waitBr);
        }

        // Action buttons or USB quick-guide steps
        if (hasSerialActions) {
            const int bGap = 12;
            const int bW = (snBoxW - bGap) / 2;
            const int bH = 40;
            const int bY = cardY + 200;

            // Copy SN button
            maskCopyRect_ = RECT{snBoxX, bY, snBoxX + bW, bY + bH};
            const bool justCopied = std::chrono::steady_clock::now() < maskCopiedUntil_;
            FillRounded(g, Gdiplus::Rect(snBoxX, bY, bW, bH), 10,
                        justCopied ? Theme::BannerOkBg() : Theme::CardBgLight());
            StrokeRounded(g, Gdiplus::Rect(snBoxX, bY, bW, bH), 10,
                          justCopied ? Theme::BannerOkBorder() : Theme::CardBorder());
            Gdiplus::SolidBrush cTxtBr(Theme::ToGdi(justCopied ? Theme::BannerOkText() : Theme::TextPrimary()));
            g.DrawString(justCopied ? L"Copied SN!" : L"Copy SN", -1, &fRowVal,
                         Gdiplus::RectF((float)snBoxX, (float)bY, (float)bW, (float)bH), &fmtCenter, &cTxtBr);

            // Check Again button
            const int ckX = snBoxX + bW + bGap;
            maskCheckRect_ = RECT{ckX, bY, ckX + bW, bY + bH};
            FillRoundedGradient(g, Gdiplus::Rect(ckX, bY, bW, bH), 10, Gdiplus::Color(255, 37, 99, 235),
                                Gdiplus::Color(255, 29, 78, 216));
            Gdiplus::SolidBrush wBr(Gdiplus::Color(255, 255, 255, 255));
            g.DrawString(isChecking ? L"Checking..." : L"Check Again", -1, &fRowVal,
                         Gdiplus::RectF((float)ckX, (float)bY, (float)bW, (float)bH), &fmtCenter, &wBr);
        } else {
            Gdiplus::Font fHint(L"Segoe UI", 8.2f, Gdiplus::FontStyleRegular);
            g.DrawString(L"1. Connect USB    \x2022    2. Unlock & Tap Trust    \x2022    3. Auto-Verify SN", -1, &fHint,
                         Gdiplus::RectF((float)(cardX + 20), (float)(cardY + 196), (float)(cardW - 40), 26.0f),
                         &fmtCenter, &bMuted);
        }
    } else if (ShouldShowMenuPicker()) {
        // 3c. Service Selection Overlay (guides customer to explicitly choose the menu/function)
        const int areaX = kSidebarW + 1;
        const int areaW = w - areaX;
        Gdiplus::SolidBrush pickBg(Gdiplus::Color(255, 243, 245, 250));
        g.FillRectangle(&pickBg, areaX, 0, areaW, bodyH);

        const int pCardW = std::min(510, areaW - 36);
        const int pCardH = 368;
        const int pCardX = areaX + (areaW - pCardW) / 2;
        const int pCardY = std::max(14, (bodyH - pCardH) / 2);
        Gdiplus::Rect pCardR(pCardX, pCardY, pCardW, pCardH);
        FillRounded(g, pCardR, 16, Theme::CardBg());
        StrokeRounded(g, pCardR, 16, Theme::CardBorder());

        Gdiplus::Font fPickHead(L"Segoe UI Semibold", 12.2f, Gdiplus::FontStyleBold);
        Gdiplus::Font fPickItemTitle(L"Segoe UI Semibold", 9.6f, Gdiplus::FontStyleBold);
        Gdiplus::Font fPickItemSub(L"Segoe UI", 8.2f, Gdiplus::FontStyleRegular);
        Gdiplus::Font fPickBadge(L"Segoe UI Semibold", 7.4f, Gdiplus::FontStyleBold);

        // Verified badge (top right of card)
        const int vbW = 98, vbH = 24;
        const int vbX = pCardX + pCardW - 22 - vbW;
        const int vbY = pCardY + 20;
        FillRounded(g, Gdiplus::Rect(vbX, vbY, vbW, vbH), 12, Theme::BannerOkBg());
        StrokeRounded(g, Gdiplus::Rect(vbX, vbY, vbW, vbH), 12, Theme::BannerOkBorder());
        Gdiplus::SolidBrush vbDot(Theme::ToGdi(Theme::Green()));
        g.FillEllipse(&vbDot, vbX + 9, vbY + 8, 7, 7);
        Gdiplus::SolidBrush vbTxt(Theme::ToGdi(Theme::BannerOkText()));
        g.DrawString(L"SN VERIFIED", -1, &fPickBadge,
                     Gdiplus::RectF((float)(vbX + 16), (float)vbY, (float)(vbW - 20), (float)vbH), &fmtCenter,
                     &vbTxt);

        g.DrawString(L"Select a Service to Continue", -1, &fPickHead,
                     Gdiplus::RectF((float)(pCardX + 22), (float)(pCardY + 18), (float)(pCardW - 140), 26.0f),
                     &fmtLeft, &bPrimary);

        const std::wstring pickDevInfo =
            valModel_ + L"  \x2022  iOS " + valIos_ + L"  \x2022  " + DisplayValue(valSerial_);
        g.DrawString(pickDevInfo.c_str(), -1, &fSub,
                     Gdiplus::RectF((float)(pCardX + 22), (float)(pCardY + 46), (float)(pCardW - 44), 20.0f),
                     &fmtLeft, &bSecondary);

        g.DrawLine(&sepPen, pCardX + 22, pCardY + 74, pCardX + pCardW - 22, pCardY + 74);

        g.DrawString(L"Choose the task you want to perform on this device:", -1, &fRowCap,
                     Gdiplus::RectF((float)(pCardX + 22), (float)(pCardY + 84), (float)(pCardW - 44), 20.0f),
                     &fmtLeft, &bSecondary);

        const int iosMajor = ToolPaths::MajorIosVersion(valIos_);
        const int recIdx = (iosMajor >= 27) ? 1 : (iosMajor > 0 ? 0 : -1);
        const wchar_t* itemDescs[3] = {
            L"Direct USB mode (no app needed). Best for iOS 18.0 \x2013 26.x.",
            L"Supports iOS 27.0 \x2013 27.3.1. Step 1: Install App & open VTool USB. Step 2: Start.",
            L"Supports up to iOS 27.3.1. Remove MDM Remote Management profile via USB.",
        };

        const int itemX = pCardX + 22;
        const int itemW = pCardW - 44;
        const int itemH = 70;
        const int itemGap = 10;
        for (int i = 0; i < 3; ++i) {
            const int iy = pCardY + 112 + i * (itemH + itemGap);
            menuPickerRects_[i] = RECT{itemX, iy, itemX + itemW, iy + itemH};
            const bool isRec = (i == recIdx);
            Gdiplus::Rect ir(itemX, iy, itemW - 1, itemH - 1);
            FillRounded(g, ir, 11, isRec ? softTints[i] : Theme::CardBgLight());
            StrokeRounded(g, ir, 11, isRec ? kServiceCards[i].accent : Theme::CardBorder(), isRec ? 1.3f : 1.0f);

            Gdiplus::Rect bar(itemX + 3, iy + 14, 4, itemH - 28);
            FillRounded(g, bar, 2, kServiceCards[i].accent);

            g.DrawString(kServiceCards[i].title, -1, &fPickItemTitle,
                         Gdiplus::RectF((float)(itemX + 18), (float)(iy + 12), (float)(itemW - 138), 22.0f),
                         &fmtLeft, &bPrimary);
            g.DrawString(itemDescs[i], -1, &fPickItemSub,
                         Gdiplus::RectF((float)(itemX + 18), (float)(iy + 36), (float)(itemW - 46), 22.0f),
                         &fmtLeft, &bSecondary);

            if (isRec) {
                const int rbW = 92, rbH = 20;
                const int rbX = itemX + itemW - 32 - rbW;
                const int rbY = iy + 13;
                FillRounded(g, Gdiplus::Rect(rbX, rbY, rbW, rbH), 10, kServiceCards[i].accent);
                Gdiplus::SolidBrush wBr(Gdiplus::Color(255, 255, 255, 255));
                g.DrawString(L"RECOMMENDED", -1, &fPickBadge,
                             Gdiplus::RectF((float)rbX, (float)rbY, (float)rbW, (float)rbH), &fmtCenter, &wBr);
            }

            Gdiplus::Font fArrow(L"Segoe UI Semibold", 13.0f, Gdiplus::FontStyleBold);
            Gdiplus::SolidBrush arrBr(Theme::ToGdi(isRec ? kServiceCards[i].accent : Theme::TextMuted()));
            g.DrawString(L"\x203A", -1, &fArrow,
                         Gdiplus::RectF((float)(itemX + itemW - 26), (float)iy, 18.0f, (float)itemH), &fmtCenter,
                         &arrBr);
        }
    }

    // 4. Bottom Copyright Bar
    const int barTop = bodyH;
    Gdiplus::SolidBrush barBrush(Theme::ToGdi(Theme::BottomBarBg()));
    g.FillRectangle(&barBrush, 0, barTop, w, kBottomBarH);
    g.DrawLine(&sepPen, 0, barTop, w, barTop);

    g.DrawString(L"Copyright \x00A9 2026 V-Tool Pro. All rights reserved.", -1, &fSub,
                 Gdiplus::RectF(16.0f, (float)barTop, (float)(w - 32), (float)kBottomBarH), &fmtCenter, &bMuted);
}

void MainWindow::DrawStartButton(Gdiplus::Graphics& g, const RECT& rc, bool hover, bool enabled) {
    Gdiplus::Rect r(rc.left, rc.top, rc.right - rc.left - 1, rc.bottom - rc.top - 1);
    if (enabled) {
        Gdiplus::Color c1 = hover ? Gdiplus::Color(255, 255, 125, 45) : Gdiplus::Color(255, 255, 107, 26);
        Gdiplus::Color c2 = hover ? Gdiplus::Color(255, 240, 72, 85) : Gdiplus::Color(255, 230, 57, 70);
        if (serviceMode_ == ServiceMode::HiddenIos18_26) {
            c1 = hover ? Gdiplus::Color(255, 59, 130, 246) : Gdiplus::Color(255, 37, 99, 235);
            c2 = hover ? Gdiplus::Color(255, 37, 99, 235) : Gdiplus::Color(255, 29, 78, 216);
        } else if (serviceMode_ == ServiceMode::HiddenIos27) {
            c1 = hover ? Gdiplus::Color(255, 139, 92, 246) : Gdiplus::Color(255, 124, 58, 237);
            c2 = hover ? Gdiplus::Color(255, 109, 40, 217) : Gdiplus::Color(255, 91, 33, 182);
        }
        FillRoundedGradient(g, r, 10, c1, c2);
    } else {
        FillRounded(g, r, 10, Theme::BtnFace());
    }
    COLORREF text = enabled ? RGB(255, 255, 255) : Theme::BtnText();
    Gdiplus::Font font(L"Segoe UI Semibold", 10.0f, Gdiplus::FontStyleBold);
    Gdiplus::SolidBrush brush(Theme::ToGdi(text));
    Gdiplus::StringFormat fmt;
    fmt.SetAlignment(Gdiplus::StringAlignmentCenter);
    fmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    g.DrawString(btnText_.c_str(), -1, &font, Gdiplus::RectF((float)r.X, (float)r.Y, (float)r.Width, (float)r.Height),
                 &fmt, &brush);
    if (busy_.load()) {
        const float t = std::chrono::duration<float>(std::chrono::steady_clock::now() - animStart_).count();
        const float angle = std::fmod(t * 360.0f, 360.0f);
        const Gdiplus::Color ac = Theme::ToGdi(kServiceCards[static_cast<int>(serviceMode_)].accent);
        Gdiplus::Pen spinPen(ac, 2.4f);
        spinPen.SetStartCap(Gdiplus::LineCapRound);
        spinPen.SetEndCap(Gdiplus::LineCapRound);
        const float spX = (float)(r.X + 20);
        const float spY = (float)(r.Y + (r.Height - 16) / 2);
        g.DrawArc(&spinPen, spX, spY, 16.0f, 16.0f, angle, 260.0f);
    }
}

void MainWindow::DrawInstallAppButton(Gdiplus::Graphics& g, const RECT& rc, bool hover, bool enabled) {
    Gdiplus::Rect r(rc.left, rc.top, rc.right - rc.left - 1, rc.bottom - rc.top - 1);
    if (enabled) {
        Gdiplus::Color c1 = hover ? Gdiplus::Color(255, 59, 130, 246) : Gdiplus::Color(255, 37, 99, 235);
        Gdiplus::Color c2 = hover ? Gdiplus::Color(255, 14, 165, 233) : Gdiplus::Color(255, 2, 132, 199);
        FillRoundedGradient(g, r, 10, c1, c2);
    } else {
        FillRounded(g, r, 10, Theme::BtnFace());
    }
    COLORREF text = enabled ? RGB(255, 255, 255) : Theme::BtnText();
    Gdiplus::Font font(L"Segoe UI Semibold", 9.5f, Gdiplus::FontStyleBold);
    Gdiplus::SolidBrush brush(Theme::ToGdi(text));
    Gdiplus::StringFormat fmt;
    fmt.SetAlignment(Gdiplus::StringAlignmentCenter);
    fmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    g.DrawString(L"Install App", -1, &font, Gdiplus::RectF((float)r.X, (float)r.Y, (float)r.Width, (float)r.Height),
                 &fmt, &brush);
    if (autosign::Manager::Instance().IsBusy()) {
        const float t = std::chrono::duration<float>(std::chrono::steady_clock::now() - animStart_).count();
        const float angle = std::fmod(t * 360.0f, 360.0f);
        Gdiplus::Pen spinPen(Gdiplus::Color(255, 37, 99, 235), 2.4f);
        spinPen.SetStartCap(Gdiplus::LineCapRound);
        spinPen.SetEndCap(Gdiplus::LineCapRound);
        const float spX = (float)(r.X + 14);
        const float spY = (float)(r.Y + (r.Height - 16) / 2);
        g.DrawArc(&spinPen, spX, spY, 16.0f, 16.0f, angle, 260.0f);
    }
}

void MainWindow::DrawKillButton(Gdiplus::Graphics& g, const RECT& rc, bool hover) {
    Gdiplus::Rect r(rc.left, rc.top, rc.right - rc.left - 1, rc.bottom - rc.top - 1);
    FillRounded(g, r, 10, hover ? RGB(254, 226, 226) : Theme::BannerErrBg());
    StrokeRounded(g, r, 10, Theme::BannerErrBorder());
    Gdiplus::Font font(L"Segoe UI Semibold", 9.5f, Gdiplus::FontStyleBold);
    Gdiplus::SolidBrush brush(Theme::ToGdi(Theme::BannerErrText()));
    Gdiplus::StringFormat fmt;
    fmt.SetAlignment(Gdiplus::StringAlignmentCenter);
    fmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    g.DrawString(L"Cancel", -1, &font,
                 Gdiplus::RectF((float)r.X, (float)r.Y, (float)r.Width, (float)r.Height), &fmt, &brush);
}

void MainWindow::DrawCopyButton(Gdiplus::Graphics& g, const RECT& rc, bool hover) {
    Gdiplus::Rect r(rc.left, rc.top, rc.right - rc.left - 1, rc.bottom - rc.top - 1);
    if (hover) FillRounded(g, r, 4, Theme::CardBgLight());
    Gdiplus::Pen pen(Theme::ToGdi(Theme::TextSecondary()), 1.3f);
    g.DrawRectangle(&pen, 4, 8, 8, 8);
    g.DrawRectangle(&pen, 8, 5, 8, 8);
}

void MainWindow::Log(const std::wstring& msg, LogLevel lvl) {
    if (msg.empty()) return;
    std::wstring m = msg;
    if (m.size() > 240) m.resize(240);
    std::replace(m.begin(), m.end(), L'\0', L' ');
    m = WinUtil::Trim(m);
    std::lock_guard<std::mutex> lock(logMutex_);
    try {
        std::wofstream lf(WinUtil::CombinePath(AppPaths::LocalData(), L"run.log"), std::ios::app);
        if (lf) lf << m << L"\n";
    } catch (...) {
    }
    if (logQueue_.size() > 800) return;
    logQueue_.emplace_back(lvl, m);
}

void MainWindow::PumpLogs() {
    for (;;) {
        std::pair<LogLevel, std::wstring> item;
        {
            std::lock_guard<std::mutex> lock(logMutex_);
            if (logQueue_.empty()) break;
            item = std::move(logQueue_.front());
            logQueue_.pop_front();
        }
        AdvanceProgressFromLog(item.second);
        logLines_++;
    }
}

void MainWindow::InvokeProgress(int value, std::wstring status) {
    if (!hwnd_) return;
    {
        std::lock_guard<std::mutex> lock(progressMutex_);
        if (value >= 0) pendingProgress_ = value;
        if (!status.empty()) pendingStatus_ = std::move(status);
        if (progressScheduled_) return;
        progressScheduled_ = true;
    }
    PostMessageW(hwnd_, WM_APP_INVOKE_PROGRESS, 0, 0);
}

void MainWindow::ApplyProgressUi(int value, const std::wstring& status, bool allowStatus) {
    if (value >= 0) {
        const int clamped = std::clamp(value, 0, 100);
        progressValue_ = busy_.load() ? std::max(progressValue_, clamped) : clamped;
    }
    if (allowStatus && !status.empty()) statusText_ = status;
    RedrawUi();
}

void MainWindow::SetProgress(int value, const wchar_t* status) {
    if (!hwnd_) return;
    std::wstring st = status ? status : L"";
    InvokeProgress(value >= 0 ? value : progressValue_, std::move(st));
}

void MainWindow::AdvanceProgressFromLog(const std::wstring& msg) {
    if (!busy_) return;
    const auto low = Lower(msg);
    if (low.find(L"staging backup") != std::wstring::npos) {
        InvokeProgress(42, L"Preparing bypass configuration...");
    } else if (low.find(L"patching manifest") != std::wstring::npos) {
        InvokeProgress(45, L"Applying device profile...");
    } else if (low.find(L"please wait, restoring") != std::wstring::npos) {
        InvokeProgress(48, L"Processing MDM bypass...");
    } else if (low.find(L"restore completed") != std::wstring::npos ||
               low.find(L"restore successful") != std::wstring::npos) {
        InvokeProgress(70, L"Bypass applied - verifying...");
    } else if (low.find(L"rebooting device to finalize") != std::wstring::npos) {
        InvokeProgress(72, L"Restarting device...");
    } else if (low.find(L"v-tool pro mdm bypass completed") != std::wstring::npos) {
        InvokeProgress(100, L"MDM Bypass completed!");
    }
}

void MainWindow::SetBanner(BannerKind kind, const std::wstring& text) {
    bannerKind_ = kind;
    bannerText_ = text;
    RedrawUi();
}

void MainWindow::RefreshBanner() {
    if (kitDownloading_) {
        SetBanner(BannerKind::Info, L"Initializing workspace, please wait...");
        return;
    }
    if (autosign::Manager::Instance().IsBusy()) {
        SetBanner(BannerKind::Info, L"Installing VTool USB companion app \x2014 keep USB connected, do not unplug");
        return;
    }
    if (busy_) {
        const std::wstring opts = SelectedHideSummary();
        if (serviceMode_ == ServiceMode::HiddenIos18_26) {
            SetBanner(BannerKind::Info,
                      opts.empty() ? L"Applying Hidden iOS 18 - 26 \x2014 keep USB connected"
                                   : L"Applying (" + opts + L") \x2014 keep USB connected");
        } else if (serviceMode_ == ServiceMode::HiddenIos27) {
            SetBanner(BannerKind::Info,
                      opts.empty() ? L"Syncing Hidden iOS 27+ \x2014 keep USB & VTool USB app open"
                                   : L"Syncing (" + opts + L") \x2014 keep USB & VTool USB app open");
        } else {
            SetBanner(BannerKind::Info, L"Bypassing MDM profile \x2014 keep USB connected, do not unplug");
        }
        return;
    }
    if (step2Done_ && step3Done_) {
        const std::wstring doneOpts = lastCompletedSummary_.empty() ? SelectedHideSummary() : lastCompletedSummary_;
        if (serviceMode_ == ServiceMode::HiddenIos18_26) {
            SetBanner(BannerKind::Success,
                      doneOpts.empty() ? L"Hidden iOS 18 - 26 completed \x2014 device restarting"
                                       : L"Applied (" + doneOpts + L") \x2014 iOS 18 - 26 completed!");
        } else if (serviceMode_ == ServiceMode::HiddenIos27) {
            SetBanner(BannerKind::Success,
                      doneOpts.empty() ? L"Hidden iOS 27+ completed \x2014 device restarting"
                                       : L"Applied (" + doneOpts + L") \x2014 iOS 27+ completed!");
        } else {
            SetBanner(BannerKind::Success, L"MDM Bypass completed \x2014 keep Wi-Fi OFF until Setup Assistant finishes");
        }
        return;
    }
    if (appInstallDone_ && serviceMode_ == ServiceMode::HiddenIos27) {
        SetBanner(BannerKind::Success, L"VTool USB app installed \x2014 Trust profile, open app, then click Start Now");
        return;
    }
    if (!updateBanner_.empty()) {
        SetBanner(updateRequired_ ? BannerKind::Error : BannerKind::Info, updateBanner_);
        return;
    }
    if (deviceConnected_ && serialOutcome_.has_value() && !serialOk_) {
        if (serialOutcome_ == SerialCheckOutcome::NetworkError) {
            SetBanner(BannerKind::Error, L"Serial check failed - check internet");
        } else {
            SetBanner(BannerKind::Error,
                      L"SN not registered: " + DisplayValue(valSerial_) + L"  \x2014  Copy SN to register");
        }
        return;
    }
    if (deviceConnected_ && serialOutcome_.has_value() && serialOk_) {
        if (serviceMode_ == ServiceMode::HiddenIos18_26) {
            SetBanner(BannerKind::Success, L"Ready \x2014 Select options above and click Start Now (Direct USB)");
        } else if (serviceMode_ == ServiceMode::HiddenIos27) {
            SetBanner(BannerKind::Success, L"Step 1: Click Install App & open VTool USB  \x2022  Step 2: Click Start Now");
        } else {
            SetBanner(BannerKind::Success, L"Ready \x2014 Click Start Now to remove MDM profile via USB");
        }
        return;
    }
    SetBanner(BannerKind::None, L"");
}

void MainWindow::SetDeviceConnectedState(bool connected) {
    deviceConnected_ = connected;
    if (connected && lastSnap_) {
        std::wstring model = lastSnap_->friendlyModelName.empty() ? L"Apple iOS Device" : lastSnap_->friendlyModelName;
        std::wstring ios = lastSnap_->productVersion.empty() ? L"" : L"  |  iOS " + lastSnap_->productVersion;
        barLeftText_ = model + ios;
    } else {
        barLeftText_ = L"Device Disconnected";
    }
    RefreshActionButtons();
    LayoutUi();
}

void MainWindow::RefreshActionButtons() {
    if (!hwndBtnStart_) return;
    const bool signBusy = autosign::Manager::Instance().IsBusy();
    const bool canRun = startAllowed_ && !updateRequired_ && !kitDownloading_ && !busy_ && !signBusy && deviceConnected_ &&
                        (serialOk_ || !serialOutcome_.has_value() ||
                         serialOutcome_ == SerialCheckOutcome::NetworkError);
    EnableWindow(hwndBtnStart_, canRun);
    InvalidateRect(hwndBtnStart_, nullptr, FALSE);
    if (hwndBtnInstallApp_) {
        EnableWindow(hwndBtnInstallApp_, canRun);
        InvalidateRect(hwndBtnInstallApp_, nullptr, FALSE);
    }
}

void MainWindow::UpdateStepperVisuals() {
    RefreshActionButtons();
    LayoutUi();
}

void MainWindow::SetStartButtonEnabled(bool enabled) {
    startAllowed_ = enabled;
    RefreshActionButtons();
}

void MainWindow::RefreshSerialRow(const DeviceSnapshot& snap) {
    std::wstring serial = WinUtil::Trim(snap.serialNumber);
    if (serial.empty()) serial = L"-";
    valSerial_ = serial;
}

void MainWindow::TriggerSerialCheckAsync(const std::wstring& serial) {
    if (serial.empty()) return;
    bool expected = false;
    if (!serialChecking_.compare_exchange_strong(expected, true)) return;
    lastSerialCheck_ = std::chrono::steady_clock::now();
    std::thread([this, serial]() {
        try {
            const auto outcome = SerialAuth::Check(serial);
            checkedSerial_ = serial;
            serialOutcome_ = outcome;
            serialOk_ = (outcome == SerialCheckOutcome::Authorized);
            if (hwnd_) PostMessageW(hwnd_, WM_APP_SERIAL_DONE, 0, 0);
            Log(serialOk_ ? L"[AUTH] Serial AUTHORIZED."
                          : L"[AUTH] Serial not authorized (" + std::to_wstring(static_cast<int>(outcome)) + L").",
                serialOk_ ? LogLevel::Ok : LogLevel::Warn);
        } catch (...) {
        }
        serialChecking_ = false;
    }).detach();
}

void MainWindow::UpdateDeviceUi(const DeviceSnapshot& snap, bool verbose) {
    if (!snap.connected) {
        valModel_ = L"-";
        valIos_ = L"-";
        valImei_ = L"-";
        valSerial_ = L"-";
        valEcid_ = L"-";
        valStatus_ = L"OFFLINE";
        checkedSerial_.clear();
        serialOutcome_.reset();
        serialOk_ = false;
        menuChosen_ = false;
        lastSerialCheck_ = {};
        lastErrorStatus_.clear();
        statusIsError_ = false;
        if (!busy_) SetProgress(progressValue_, L"Waiting for USB device...");
        SetDeviceConnectedState(false);
        RefreshBanner();
        return;
    }

    if (lastSnap_.has_value() && !WinUtil::IEquals(lastSnap_->udid, snap.udid)) {
        lastErrorStatus_.clear();
        statusIsError_ = false;
        menuChosen_ = false;
    }
    lastSnap_ = snap;
    valModel_ = DisplayValue(snap.friendlyModelName);
    valIos_ = DisplayValue(snap.productVersion);
    valImei_ = DisplayValue(snap.imei);
    valEcid_ = DisplayValue(snap.ecid);
    valStatus_ = snap.statusLabel.empty() ? L"UNKNOWN" : snap.statusLabel;
    RefreshSerialRow(snap);
    SetDeviceConnectedState(true);

    const std::wstring serial = WinUtil::Trim(snap.serialNumber);
    if (!serial.empty() && !busy_) {
        const auto now = std::chrono::steady_clock::now();
        const auto elapsedSec =
            std::chrono::duration_cast<std::chrono::seconds>(now - lastSerialCheck_).count();
        const bool isNewSerial = !WinUtil::IEquals(checkedSerial_, serial);
        const bool shouldRecheck =
            isNewSerial || (!serialOk_ && elapsedSec >= 3) || (serialOk_ && elapsedSec >= 10);
        if (shouldRecheck) {
            TriggerSerialCheckAsync(serial);
        }
    }

    if (!busy_ && !autosign::Manager::Instance().IsBusy() && !menuChosen_) {
        const int iosMajor = ToolPaths::MajorIosVersion(snap.productVersion);
        if (iosMajor >= 27) {
            serviceMode_ = ServiceMode::HiddenIos27;
        } else if (iosMajor > 0 && iosMajor < 27) {
            serviceMode_ = ServiceMode::HiddenIos18_26;
        }
    }

    if (!busy_ && lastErrorStatus_.empty()) {
        const std::wstring name = snap.friendlyModelName.empty() ? L"Apple iOS Device" : snap.friendlyModelName;
        SetProgress(progressValue_, (L"Connected: " + name).c_str());
    }
    RefreshBanner();
    RefreshActionButtons();
    RedrawUi();

    if (verbose)
        Log(L"Device online: " + snap.friendlyModelName + L" (iOS " + snap.productVersion + L") - " + snap.statusLabel,
            LogLevel::Info);
}

void MainWindow::CopySerialToClipboard() {
    const std::wstring serial = DisplayValue(valSerial_);
    if (serial == L"-") {
        if (!busy_) SetProgress(progressValue_, L"No serial to copy");
        return;
    }
    if (OpenClipboard(hwnd_)) {
        EmptyClipboard();
        const size_t bytes = (serial.size() + 1) * sizeof(wchar_t);
        HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (hg) {
            wchar_t* p = static_cast<wchar_t*>(GlobalLock(hg));
            wcscpy_s(p, serial.size() + 1, serial.c_str());
            GlobalUnlock(hg);
            SetClipboardData(CF_UNICODETEXT, hg);
        }
        CloseClipboard();
        if (!busy_) SetProgress(progressValue_, (L"Serial copied: " + serial).c_str());
    }
}

void MainWindow::PostErrorStatus(const std::wstring& msg) {
    if (!hwnd_ || msg.empty()) return;
    auto* payload = new std::wstring(msg);
    if (!PostMessageW(hwnd_, WM_APP_STATUS_ERROR, 0, reinterpret_cast<LPARAM>(payload))) {
        delete payload;
    }
}

int MainWindow::ShowStep1MessageBox(const std::wstring& text) {
    SetForegroundWindow(hwnd_);
    const uint32_t flags = kMbOkCancel | kMbIconInformation | kMbDefButton1 | kMbTopmost | kMbSetForeground | kMbTaskModal;
    return MessageBoxW(hwnd_, text.c_str(), L"Step 1 finished", flags) == kMbIdOk ? IDOK : IDCANCEL;
}

void MainWindow::TriggerDeviceRefreshAsync(bool verbose) {
    bool expected = false;
    if (!isPolling_.compare_exchange_strong(expected, true)) return;
    if (busy_) {
        isPolling_ = false;
        return;
    }
    std::thread([this, verbose]() {
        try {
            const DeviceSnapshot snap = QueryDeviceSnapshot();
            auto* payload = new DeviceSnapPayload{snap, verbose};
            if (!PostMessageW(hwnd_, WM_APP_DEVICE_SNAP, 0, reinterpret_cast<LPARAM>(payload))) {
                delete payload;
                isPolling_ = false;
            }
        } catch (...) {
            isPolling_ = false;
        }
    }).detach();
}

DeviceSnapshot MainWindow::QueryDeviceSnapshot() {
    DeviceSnapshot snap;
    const std::wstring probe = Tool::Run(paths_.DeviceInfo(), L"-k UniqueDeviceID", 5000, &paths_.Dir());
    static const std::wregex udidRx(L"^[0-9A-Fa-f]{8,}(-[0-9A-Fa-f]+)*", std::regex_constants::ECMAScript);
    std::wsmatch m;
    if (!std::regex_search(probe, m, udidRx)) {
        snap.connected = false;
        snap.statusLabel = L"NO DEVICE";
        snap.statusColor = Theme::Rose();
        snap.statusBg = Theme::BadgeNoneBg();
        snap.statusDescription = L"Connect device via USB and unlock screen";
        return snap;
    }

    const std::wstring udid = WinUtil::Trim(m.str());
    snap.connected = true;
    snap.udid = udid;
    detectedUdid_ = udid;

    const auto q = [&](const wchar_t* key) {
        return CleanVal(Tool::Run(paths_.DeviceInfo(), L"-u " + udid + L" -k " + key, 5000, &paths_.Dir()));
    };
    snap.serialNumber = q(L"SerialNumber");
    snap.productType = q(L"ProductType");
    snap.productVersion = q(L"ProductVersion");
    snap.imei = q(L"InternationalMobileEquipmentIdentity");
    if (snap.imei.empty()) snap.imei = q(L"IMEI");
    snap.ecid = q(L"UniqueChipID");
    snap.friendlyModelName = MapFriendlyModel(snap.productType);
    snap.activationState = q(L"ActivationState");
    snap.deviceConfigured = q(L"DeviceConfigured");
    snap.activationRecord = q(L"ActivationRecord");

    if (snap.activationState == L"Activated" && !snap.deviceConfigured.empty()) {
        snap.statusLabel = L"ACTIVATED";
        snap.statusColor = Theme::Emerald();
        snap.statusBg = Theme::BadgeActiveBg();
        snap.statusDescription = L"Device activated and setup assistant completed.";
    } else if (snap.activationState == L"Activated") {
        snap.statusLabel = L"SETUP PENDING";
        snap.statusColor = Theme::Amber();
        snap.statusBg = Theme::BadgePendingBg();
        snap.statusDescription = L"Activated, but Setup Assistant is pending completion.";
    } else if (snap.activationState == L"Unactivated") {
        snap.statusLabel = L"DEACTIVATED";
        snap.statusColor = Theme::Purple();
        snap.statusBg = Theme::BadgeDeactBg();
        snap.statusDescription = L"Device deactivated. Ready for MDM bypass injection.";
    } else {
        snap.statusLabel = snap.activationState.empty() ? L"UNKNOWN" : WinUtil::ToUpper(snap.activationState);
        snap.statusColor = Theme::Blue();
        snap.statusBg = Theme::CardBgLight();
        snap.statusDescription = L"Reading device activation state...";
    }
    return snap;
}

bool MainWindow::EnsureSerialAuthorized(const DeviceSnapshot& snap) {
    const std::wstring serial = WinUtil::Trim(snap.serialNumber);
    if (serial.empty()) {
        Log(L"[AUTH] Serial not readable.", LogLevel::Err);
        PostErrorStatus(L"Serial not readable - unlock device & tap Trust");
        return false;
    }
    Log(L"[AUTH] Checking serial " + serial + L"...", LogLevel::Info);
    const auto outcome = SerialAuth::Check(serial);
    checkedSerial_ = serial;
    serialOutcome_ = outcome;
    serialOk_ = (outcome == SerialCheckOutcome::Authorized);
    lastSerialCheck_ = std::chrono::steady_clock::now();
    PostMessageW(hwnd_, WM_APP_SERIAL_DONE, 0, 0);
    if (serialOk_) {
        Log(L"[AUTH] Serial AUTHORIZED.", LogLevel::Ok);
        return true;
    }
    const wchar_t* msg = outcome == SerialCheckOutcome::NetworkError
                             ? L"Serial check failed - check internet & try again"
                             : L"Serial not registered - register serial & retry";
    Log(L"[AUTH] Serial not authorized.", LogLevel::Err);
    PostErrorStatus(msg);
    return false;
}

void MainWindow::OnShown() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    const HRESULT comHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool comOk = SUCCEEDED(comHr);
    Log(L"[V-Tool Pro] MDM Hide V" + std::wstring(VToolApp::Version), LogLevel::Head);
    const int cleaned = KillLingeringRestoreTools();
    CleanStagingFolder();
    Log(L"[INIT] Session ready (" + std::to_wstring(cleaned) + L" cleaned).", LogLevel::Info);
    InvokeProgress(5, L"Initializing workspace...");

    bool ok = false;
    try {
        ok = MdmKitInstaller::EnsureKit(
            paths_.Dir(),
            [this](int pct, const std::wstring& msg) { InvokeProgress(pct, msg); },
            [this](const std::wstring& msg) { Log(msg, LogLevel::Info); });
    } catch (...) {
        Log(L"[INIT] Workspace initialization failed.", LogLevel::Warn);
        ok = false;
    }

    const bool ready = ok && MdmKitInstaller::KitLooksReady(paths_.Dir());
    PostMessageW(hwnd_, WM_APP_KIT_DONE, ready ? 1 : 0, 0);

    // Background check for EXE update FIRST, then companion IPA cache sync
    if (!cancelRequested_) {
        const auto upd = AutoUpdater::CheckExeUpdate(VToolApp::Version);
        if (upd.available && !cancelRequested_ && !busy_) {
            Log(L"[UPD] New version available: v" + upd.latestVersion, LogLevel::Head);
            if (hwnd_) {
                auto* copy = new AutoUpdater::ExeUpdateInfo(upd);
                if (!PostMessageW(hwnd_, WM_APP_UPDATE_NOTICE, 0, reinterpret_cast<LPARAM>(copy))) {
                    delete copy;
                }
            }
        }
        std::wstring ipaCache;
        AutoUpdater::SyncIpaCache(ipaCache, [this](const std::wstring& m) { Log(m, LogLevel::Info); });
    }
    if (comOk) CoUninitialize();
}

void MainWindow::KillAndCleanClicked() {
    cancelRequested_ = true;
    lastErrorStatus_.clear();
    statusIsError_ = false;
    autosign::Manager::Instance().Cancel();
    KillRunningScript();
    const int killed = KillLingeringRestoreTools();
    CleanStagingFolder();
    Log(L"[PROC] Kill & Clean executed: terminated " + std::to_wstring(killed) + L" process(es) and cleaned staging.",
        LogLevel::Warn);
    if (!busy_) {
        SetProgress(0, L"Processes cleaned - ready");
    }
    LayoutUi();
    RefreshActionButtons();
}

uint32_t MainWindow::SelectedHideMask() const {
    uint32_t mask = 0;
    for (int i = 0; i < 6; ++i) {
        if (hideTweaks_[i]) mask |= kHideOptFlags[i];
    }
    return mask;
}

std::wstring MainWindow::SelectedHideSummary() const {
    std::wstring out;
    for (int i = 0; i < 6; ++i) {
        if (hideTweaks_[i]) {
            if (!out.empty()) out += L", ";
            out += kHideOptTitles[i];
        }
    }
    return out;
}

void MainWindow::SetServiceMode(ServiceMode mode) {
    if (busy_ || autosign::Manager::Instance().IsBusy()) return;
    serviceMode_ = mode;
    menuChosen_ = true;
    lastErrorStatus_.clear();
    lastCompletedSummary_.clear();
    step1Done_ = false;
    step2Done_ = false;
    step3Done_ = false;
    appInstallDone_ = false;
    statusIsError_ = false;
    btnText_ = L"Start Now";
    if (mode == ServiceMode::HiddenIos18_26) {
        SetProgress(0, L"Hide iCloud (iOS 18 - 26) ready \x2014 Direct USB (no app needed)");
    } else if (mode == ServiceMode::HiddenIos27) {
        SetProgress(0, L"Hide iCloud (up to iOS 27.3.1) \x2014 Step 1: Install App \x00B7 Step 2: Start Now");
    } else {
        SetProgress(0, deviceConnected_ ? L"Bypass MDM (All iOS) ready \x2014 Click Start Now"
                                      : L"Waiting for device...");
    }
    RefreshBanner();
    RefreshActionButtons();
    LayoutUi();
}

bool MainWindow::ShouldShowLicenseMask() const {
    return !busy_.load() && !autosign::Manager::Instance().IsBusy() && (!deviceConnected_ || !serialOk_);
}

bool MainWindow::ShouldShowMenuPicker() const {
    return !ShouldShowLicenseMask() && !busy_.load() && !autosign::Manager::Instance().IsBusy() && !menuChosen_;
}

bool MainWindow::IsSerialLocked() const {
    return deviceConnected_ && serialOutcome_.has_value() && !serialOk_ &&
           serialOutcome_ != SerialCheckOutcome::NetworkError;
}

void MainWindow::OnLButtonDown(int x, int y) {
    if (busy_ || autosign::Manager::Instance().IsBusy()) return;
    POINT pt{x, y};
    if (ShouldShowLicenseMask()) {
        if (PtInRect(&maskCopyRect_, pt)) {
            CopySerialToClipboard();
            maskCopiedUntil_ = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            RedrawUi();
            return;
        }
        if (PtInRect(&maskCheckRect_, pt) && lastSnap_ && lastSnap_->connected && !serialChecking_.load()) {
            const std::wstring sn = WinUtil::Trim(lastSnap_->serialNumber);
            if (!sn.empty()) {
                lastSerialCheck_ = {};
                serialOutcome_.reset();
                TriggerSerialCheckAsync(sn);
                RedrawUi();
            }
            return;
        }
        return;
    }
    if (PtInRect(&bannerCopyRect_, pt)) {
        CopySerialToClipboard();
        return;
    }
    if (IsSerialLocked()) return;
    for (int i = 0; i < 3; ++i) {
        if (PtInRect(&serviceRowRects_[i], pt)) {
            SetServiceMode(static_cast<ServiceMode>(i));
            return;
        }
    }
    if (ShouldShowMenuPicker()) {
        for (int i = 0; i < 3; ++i) {
            if (PtInRect(&menuPickerRects_[i], pt)) {
                SetServiceMode(static_cast<ServiceMode>(i));
                return;
            }
        }
        return;
    }
    if (serviceMode_ == ServiceMode::HiddenIos18_26 || serviceMode_ == ServiceMode::HiddenIos27) {
        for (int i = 0; i < 6; ++i) {
            if (PtInRect(&hideOptRects_[i], pt)) {
                hideTweaks_[i] = !hideTweaks_[i];
                RedrawUi();
                return;
            }
        }
    }
}

void MainWindow::InstallAppClicked() {
    if (busy_ || kitDownloading_ || autosign::Manager::Instance().IsBusy()) return;
    if (serviceMode_ != ServiceMode::HiddenIos27) return;
    if (!lastSnap_ || !lastSnap_->connected) {
        PostErrorStatus(L"No USB device detected - connect & trust iPhone");
        return;
    }
    const int iosMajor = ToolPaths::MajorIosVersion(lastSnap_->productVersion);
    if (iosMajor > 0 && iosMajor < 27) {
        PostErrorStatus(L"Device is iOS < 27 - switch to Hidden iOS 18 - 26");
        return;
    }
    if (serialOutcome_.has_value() && !serialOk_) {
        PostErrorStatus(serialOutcome_ == SerialCheckOutcome::NetworkError
                            ? L"Serial check failed - check internet & try again"
                            : L"Serial not registered - register serial & retry");
        return;
    }

    lastErrorStatus_.clear();
    statusIsError_ = false;
    SetProgress(5, L"Preparing to install VTool USB app...");

    autosign::Manager::Instance().SetCallbacks(
        [this](const std::string& msg) { Log(ng::utf8_to_w(msg), LogLevel::Info); },
        [this](const autosign::FlowSnapshot& snap) {
            if (!hwnd_) return;
            auto* copy = new autosign::FlowSnapshot(snap);
            if (!PostMessageW(hwnd_, WM_APP_AUTOSIGN_FLOW, 0, reinterpret_cast<LPARAM>(copy))) {
                delete copy;
            }
        });

    const std::string udid = ng::w_to_utf8(lastSnap_->udid);
    const std::string sn = ng::w_to_utf8(WinUtil::Trim(lastSnap_->serialNumber));
    const std::string ptype = ng::w_to_utf8(lastSnap_->productType);
    const std::string devKind = (ptype.find("iPad") != std::string::npos) ? "ipad" : "iphone";
    const uint32_t mask = SelectedHideMask();
    autosign::Manager::Instance().StartAutoInstall(udid, sn, devKind, "", false,
                                                   mask ? mask : ng::Tweak_HideICloud, true);
    LayoutUi();
    RefreshBanner();
    RefreshActionButtons();
}

void MainWindow::StartRemoveMdmClicked() {
    if (busy_ || kitDownloading_ || autosign::Manager::Instance().IsBusy()) return;
    cancelRequested_ = false;
    lastErrorStatus_.clear();
    statusIsError_ = false;
    step1Done_ = false;
    step2Done_ = false;
    step3Done_ = false;
    progressValue_ = 0;
    if (serviceMode_ == ServiceMode::HiddenMdm) {
        SetProgress(2, L"Starting MDM Bypass...");
        GuardAction(&MainWindow::RunStartRemoveMdm);
    } else {
        if (SelectedHideMask() == 0) {
            PostErrorStatus(L"Select at least one Hidden option before starting");
            return;
        }
        SetProgress(2, serviceMode_ == ServiceMode::HiddenIos27 ? L"Starting Hidden (iOS 27+)..."
                                                               : L"Starting Hidden (iOS 18 - 26)...");
        GuardAction(&MainWindow::RunStartHidden);
    }
}

void MainWindow::RunStartHidden() {
    const ng::ApplyIosMode applyMode = (serviceMode_ == ServiceMode::HiddenIos27)
                                           ? ng::ApplyIosMode::AppPayload
                                           : ng::ApplyIosMode::DirectUsb;
    const uint32_t mask = SelectedHideMask();

    ng::set_log_callback([this](const std::string& s) {
        const std::wstring ws = ng::utf8_to_w(s);
        Log(ws, LogLevel::Info);
        if (s.find("Skip MDM") != std::string::npos) {
            InvokeProgress(25, L"Applying Skip MDM...");
        } else if (s.find("Pushing USB payloads") != std::string::npos) {
            InvokeProgress(45, L"Sending configuration to VTool USB app...");
        } else if (s.find("Waiting for VTool USB") != std::string::npos) {
            InvokeProgress(55, L"Waiting for VTool USB app on iPhone...");
        } else if (s.find("AirTraffic") != std::string::npos) {
            InvokeProgress(40, L"Deploying AirTraffic payloads...");
        } else if (s.find("mobilebackup2") != std::string::npos) {
            InvokeProgress(55, L"Applying system configuration...");
        } else if (s.find("[usb-wait]") != std::string::npos) {
            InvokeProgress(65, L"Applying configuration on iPhone...");
        } else if (s.find("VTool USB apply succeeded") != std::string::npos) {
            InvokeProgress(80, L"Configuration applied on iPhone...");
        } else if (s.find("Restarting iPhone") != std::string::npos) {
            InvokeProgress(85, L"Restarting device...");
        } else if (s.find("waiting for device to reconnect") != std::string::npos) {
            InvokeProgress(92, L"Waiting for device to reconnect...");
        }
    });

    SetProgress(10, L"Connecting to device...");
    ng::Device dev;
    if (!dev.open()) {
        Log(L"[ERROR] No USB device detected.", LogLevel::Err);
        PostErrorStatus(L"No iPhone detected - unlock & tap Trust This Computer");
        return;
    }
    if (dev.passcode_enabled) {
        Log(L"[!] Passcode is ON - turn off Passcode first.", LogLevel::Err);
        PostErrorStatus(L"Passcode is ON - turn off Passcode in Settings first");
        return;
    }

    DeviceSnapshot snap;
    snap.connected = true;
    snap.udid = ng::utf8_to_w(dev.udid);
    snap.serialNumber = ng::utf8_to_w(dev.serial_number);
    snap.productType = ng::utf8_to_w(dev.product_type);
    snap.productVersion = ng::utf8_to_w(dev.product_version);
    snap.imei = ng::utf8_to_w(dev.imei);
    snap.friendlyModelName = lastSnap_ ? lastSnap_->friendlyModelName : snap.productType;
    runSnap_ = snap;

    SetProgress(18, L"Verifying device license...");
    if (!EnsureSerialAuthorized(snap) || cancelRequested_) return;

    const int iosMajor = dev.product_version.empty() ? 0 : std::atoi(dev.product_version.c_str());
    if (applyMode == ng::ApplyIosMode::DirectUsb && iosMajor >= 27) {
        PostErrorStatus(L"Device is iOS 27+ - switch to Hidden iOS 27+ & Install App");
        return;
    }
    if (applyMode == ng::ApplyIosMode::AppPayload && iosMajor > 0 && iosMajor < 27) {
        PostErrorStatus(L"Device is iOS 18-26 - switch to Hidden iOS 18 - 26");
        return;
    }

    SetProgress(30, L"Applying Hidden configuration...");
    ng::Supervision sup;
    const bool ok = ng::do_apply(dev, mask, true, sup, false, {}, true, applyMode);
    if (cancelRequested_) return;

    if (ok) {
        step2Done_ = true;
        step3Done_ = true;
        lastCompletedSummary_ = SelectedHideSummary();
        SetProgress(100, serviceMode_ == ServiceMode::HiddenIos27 ? L"Hidden iOS 27+ completed!"
                                                                  : L"Hidden iOS 18 - 26 completed!");
        notify::JobNotifyInfo ninfo;
        ninfo.device_name = dev.device_name;
        ninfo.product_type = dev.product_type;
        ninfo.ios_version = dev.product_version;
        ninfo.serial = dev.serial_number;
        ninfo.imei = dev.imei;
        ninfo.udid = dev.udid;
        ninfo.modules = notify::FormatModulesList(mask);
        notify::NotifyJobSuccess(ninfo);
        notify::SendServerTelemetry("INFO", dev.serial_number, dev.udid, dev.product_type,
                                    "Hidden Process completed: " + ninfo.modules);
        if (hwnd_) PostMessageW(hwnd_, WM_APP_FINISH_POPUP, 0, 0);
    } else {
        notify::SendServerTelemetry("ERROR", dev.serial_number, dev.udid, dev.product_type,
                                    "Hidden Process failed: do_apply returned false");
        PostErrorStatus(applyMode == ng::ApplyIosMode::AppPayload
                            ? L"Process incomplete - keep VTool USB app open & retry"
                            : L"Process incomplete - keep USB connected & retry");
    }
}

void MainWindow::GuardAction(void (MainWindow::*action)()) {
    if (busy_) {
        Log(L"[PROC] Another operation is currently in progress. Click Kill & Clean to abort.", LogLevel::Warn);
        return;
    }
    busy_ = true;
    cancelRequested_ = false;
    KillTimer(hwnd_, kTimerPoll);
    EnableWindow(hwndBtnStart_, FALSE);
    if (hwndBtnInstallApp_) EnableWindow(hwndBtnInstallApp_, FALSE);
    LayoutUi();
    RefreshBanner();
    SetProgress(step1Done_ ? 76 : 3, L"Cleaning previous session...");

    if (worker_.joinable()) worker_.join();
    worker_ = std::thread([this, action]() {
        try {
            const int killed = KillLingeringRestoreTools();
            CleanStagingFolder();
            if (killed > 0) {
                Log(L"[PROC] Pre-flight cleaned " + std::to_wstring(killed) + L" lingering process(es).", LogLevel::Info);
            }
            if (!cancelRequested_) (this->*action)();
        } catch (...) {
            Log(L"[CRITICAL ERROR] Operation failed.", LogLevel::Err);
        }
        // Always terminate any remaining helper/restore processes and clean staging when done
        KillRunningScript();
        KillLingeringRestoreTools();
        CleanStagingFolder();
        if (hwnd_) PostMessageW(hwnd_, WM_APP_OP_COMPLETE, 0, 0);
    });
}

void MainWindow::RunStartRemoveMdm() {
    SetProgress(6, L"Preparing environment...");
    if (!MdmKitInstaller::EnsureKit(
            paths_.Dir(),
            [this](int pct, const std::wstring& msg) {
                InvokeProgress(6 + (pct * 4 / 100), msg);
                Log(msg, LogLevel::Info);
            },
            [this](const std::wstring& msg) { Log(msg, LogLevel::Info); })) {
        Log(L"[ERROR] Could not prepare environment.", LogLevel::Err);
        PostErrorStatus(L"Workspace init failed - restart tool & try again");
        return;
    }
    if (cancelRequested_) return;

    if (!WinUtil::FileExists(paths_.PatchScript())) {
        Log(L"[ERROR] Required module missing.", LogLevel::Err);
        PostErrorStatus(L"Engine module missing - restart tool & try again");
        return;
    }

    SetProgress(12, L"Connecting to device...");
    DeviceSnapshot snap = QueryDeviceSnapshot();
    auto* uiSnap = new DeviceSnapPayload{snap, true};
    SendMessageW(hwnd_, WM_APP_UI_DEVICE, 0, reinterpret_cast<LPARAM>(uiSnap));
    detectedUdid_ = snap.udid;
    if (!snap.connected) {
        Log(L"[ERROR] No iPhone detected.", LogLevel::Err);
        PostErrorStatus(L"No iPhone detected - unlock & tap Trust This Computer");
        return;
    }

    runSnap_ = snap;
    SetProgress(16, L"Verifying device license...");
    if (!EnsureSerialAuthorized(snap) || cancelRequested_) return;

    const bool modern = ToolPaths::MajorIosVersion(snap.productVersion) >= 27;

    if (ToolPaths::MajorIosVersion(snap.productVersion) >= 26 &&
        !WinUtil::IEquals(snap.activationState, L"Activated")) {
        SetProgress(20, L"Preparing device...");
        Log(L"[INFO] Preparing device state...", LogLevel::Info);
        TryActivateDevice(snap.udid);
    }
    if (cancelRequested_) return;

    std::wstring donor = paths_.ResolveBypassDonorPath(snap.productVersion);
    const std::wstring* donorPtr = donor.empty() ? nullptr : &donor;

    if (modern) {
        SetProgress(22, L"Preparing device connection...");
        Log(L"[INFO] Preparing device for MDM bypass...", LogLevel::Info);
        RebootAndWaitForBackupService(snap.udid);
        if (cancelRequested_) return;
        SetProgress(41, L"Waiting for USB connection...");
        WaitForUsbAfterRestore(snap.udid, 60, 41);
        if (cancelRequested_) return;
    }

    SetProgress(42, L"Applying MDM bypass profile...");
    if (!RunScriptStepWithRestoreRetries(1, true, donorPtr, 5) || cancelRequested_) {
        if (!cancelRequested_) {
            const wchar_t* errText = L"MDM Bypass failed - unlock/trust USB & close 3uTools/iTunes";
            if (lastRestoreError_ == -211) {
                errText = L"Error 211: Find My iPhone is ON - turn OFF FMI & retry";
            }
            PostErrorStatus(errText);
        }
        return;
    }

    KillLingeringRestoreTools();
    CleanStagingFolder();
    SetProgress(75, L"Waiting for device to restart...");
    Log(L"[INFO] Step 1 completed - waiting for device...", LogLevel::Info);

    if (!SleepCancelable(6000)) return;
    SetProgress(78, L"Waiting for USB reconnection...");
    PrepUsbStackForRestore(true);
    if (WaitForUsbAfterRestore(snap.udid, 180)) {
        Log(L"[OK] Device reconnected.", LogLevel::Ok);
        SetProgress(85, L"Device online - finalizing bypass...");
        if (!SleepCancelable(3000)) return;
    } else if (!cancelRequested_) {
        Log(L"[WARN] USB slow - continuing...", LogLevel::Warn);
    }
    if (cancelRequested_) return;

    SetProgress(86, L"Finalizing MDM removal...");
    RunFinishWithoutRestore();
}

void MainWindow::RunFinishActivation() {
    if (!step1Done_) {
        Log(L"[ERROR] Complete Step 1 before Finish Activation.", LogLevel::Err);
        return;
    }
    DeviceSnapshot snap = runSnap_.value_or(QueryDeviceSnapshot());
    if (!EnsureSerialAuthorized(snap) || cancelRequested_) return;
    RunFinishWithoutRestore();
}

void MainWindow::RunFinishWithoutRestore() {
    Log(L"[STEP 2] Finalizing MDM removal...", LogLevel::Head);

    bool deactivated = false;
    for (int attempt = 1; attempt <= 8 && !deactivated && !cancelRequested_; ++attempt) {
        InvokeProgress(86 + attempt, L"Finalizing MDM removal...");
        if (attempt > 1) {
            Log(L"[STEP 2] Waiting for device (" + std::to_wstring(attempt) + L"/8)...", LogLevel::Warn);
            if (!SleepCancelable(4000)) return;
            WaitForDeviceAfterRestore(detectedUdid_);
            if (cancelRequested_) return;
        }
        deactivated = RunDeactivateInternal();
    }

    if (cancelRequested_) return;
    if (deactivated) {
        SetProgress(96, L"Restarting device to finish...");
        RebootDevice(L"finalizing bypass");
    }

    KillRunningScript();
    KillLingeringRestoreTools();
    CleanStagingFolder();

    if (deactivated) {
        step2Done_ = true;
        step3Done_ = true;
        SetProgress(100, L"MDM Bypass completed!");
        UpdateStepperVisuals();
        Log(L"V-TOOL PRO MDM BYPASS COMPLETED SUCCESSFULLY!", LogLevel::Ok);
        if (hwnd_) PostMessageW(hwnd_, WM_APP_FINISH_POPUP, 0, 0);
    } else {
        UpdateStepperVisuals();
        Log(L"[STEP 2] Finalization incomplete.", LogLevel::Err);
        PostErrorStatus(L"Finalization incomplete - trust USB & click Start to retry");
    }
}

void MainWindow::KillRunningScript() {
    std::lock_guard<std::mutex> lock(procMutex_);
    if (runningJob_) {
        TerminateJobObject(runningJob_, 1);
        CloseHandle(runningJob_);
        runningJob_ = nullptr;
    }
    if (runningScript_) {
        TerminateProcess(runningScript_, 1);
        WaitForSingleObject(runningScript_, 3000);
        CloseHandle(runningScript_);
        runningScript_ = nullptr;
    }
}

int MainWindow::KillLingeringRestoreTools() {
    return KillProcessByNames(kRestoreToolNames, std::size(kRestoreToolNames));
}

void MainWindow::CleanStagingFolder() {
    const auto staged = WinUtil::CombinePath(paths_.Dir(), L"patched");
    if (WinUtil::DirectoryExists(staged)) {
        WinUtil::DeleteDirectoryRecursive(staged);
    }
}

bool MainWindow::SleepCancelable(int totalMs) {
    int elapsed = 0;
    while (elapsed < totalMs) {
        if (cancelRequested_) return false;
        const int chunk = std::min(200, totalMs - elapsed);
        Sleep(chunk);
        elapsed += chunk;
    }
    return !cancelRequested_;
}

void MainWindow::PrepUsbStackForRestore(bool restartAppleMobileDeviceService) {
    KillLingeringRestoreTools();
    if (!restartAppleMobileDeviceService) {
        Sleep(400);
        return;
    }
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::wstring cmd =
        L"cmd.exe /c net stop \"Apple Mobile Device Service\" & net start \"Apple Mobile Device Service\"";
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(L'\0');
    if (CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 45000);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    Sleep(2000);
}

void MainWindow::RebootDevice(const wchar_t* reason) {
    std::wstring udid = detectedUdid_;
    if (udid.empty()) udid = QueryDeviceSnapshot().udid;
    Log(std::wstring(L"[INFO] Rebooting device - ") + reason, LogLevel::Head);
    const std::wstring deviceHelper = WinUtil::CombinePath(paths_.Dir(), L"device_helper.exe");
    std::wstring output;
    if (WinUtil::FileExists(deviceHelper)) {
        output = Tool::Run(deviceHelper, L"device-reboot " + udid, 30000, &paths_.Dir());
    } else {
        if (!WinUtil::FileExists(paths_.Restart())) {
            Log(L"[WARN] finish.dll not found - reboot the device manually.", LogLevel::Warn);
            return;
        }
        output = udid.empty() ? Tool::Run(paths_.Restart(), L"restart", 30000, &paths_.Dir())
                              : Tool::Run(paths_.Restart(), L"-u " + udid + L" restart", 30000, &paths_.Dir());
    }
    for (const auto& line : WinUtil::SplitLines(output)) {
        const std::wstring t = WinUtil::Trim(line);
        if (!t.empty()) Log(t, LogLevel::Info);
    }
}

void MainWindow::RebootAndWaitForBackupService(const std::wstring& udid) {
    Log(L"[INFO] Restarting device...", LogLevel::Head);
    KillLingeringRestoreTools();
    RebootDevice(L"preparing device");
    KillLingeringRestoreTools();
    constexpr int waitSeconds = 55;
    for (int s = 0; s <= waitSeconds; ++s) {
        if (cancelRequested_) return;
        InvokeProgress(22 + (s * 18 / waitSeconds), L"Preparing device connection...");
        if (s == 10) {
            PrepUsbStackForRestore(true);
        }
        if (s >= 18 && (s % 3 == 0) && DeviceUsbReachable(udid)) {
            break;
        }
        if (s < waitSeconds && !SleepCancelable(1000)) return;
    }
    PrepUsbStackForRestore(false);
    KillLingeringRestoreTools();
}

bool MainWindow::DeviceUsbReachable(const std::wstring& udid) {
    const std::wstring probe = udid.empty()
                                   ? CleanVal(Tool::Run(paths_.DeviceInfo(), L"-k UniqueDeviceID", 5000, &paths_.Dir()))
                                   : CleanVal(Tool::Run(paths_.DeviceInfo(), L"-u " + udid + L" -k UniqueDeviceID", 5000,
                                                        &paths_.Dir()));
    return !probe.empty();
}

bool MainWindow::WaitForUsbAfterRestore(const std::wstring& udid, int waitSeconds, int basePct) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(waitSeconds);
    while (std::chrono::steady_clock::now() < deadline) {
        if (cancelRequested_) return false;
        if (DeviceUsbReachable(udid)) return true;
        const auto left = std::chrono::duration_cast<std::chrono::seconds>(deadline - std::chrono::steady_clock::now())
                              .count();
        const int elapsed = std::max(0, waitSeconds - static_cast<int>(left));
        const int pct = basePct + std::min(7, elapsed * 7 / std::max(1, waitSeconds));
        InvokeProgress(pct, basePct < 50 ? L"Waiting for USB connection..." : L"Waiting for device reconnection...");
        if (!SleepCancelable(2500)) return false;
    }
    return DeviceUsbReachable(udid);
}

void MainWindow::WaitForDeviceAfterRestore(const std::wstring& udid) {
    Log(L"[INFO] Waiting for the device to come back on USB...", LogLevel::Info);
    if (WaitForUsbAfterRestore(udid, 240)) {
        Log(L"[OK] Device is back online.", LogLevel::Ok);
        SleepCancelable(5000);
        return;
    }
    if (!cancelRequested_) Log(L"[WARN] Device not seen yet. Stay on Setup / Remote Management.", LogLevel::Warn);
}

void MainWindow::TryActivateDevice(const std::wstring& udid) {
    const std::wstring actExe = WinUtil::CombinePath(paths_.Dir(), L"ideviceactivation.exe");
    std::wstring output;
    if (WinUtil::FileExists(actExe))
        output = Tool::Run(actExe, L"activate", 90000, &paths_.Dir());
    else if (WinUtil::FileExists(paths_.Activate()))
        output = Tool::Run(paths_.Activate(), L"activate", 90000, &paths_.Dir());
    else {
        Log(L"[WARN] No activation tool in kit.", LogLevel::Warn);
        return;
    }
    for (const auto& line : WinUtil::SplitLines(output)) {
        const std::wstring t = WinUtil::Trim(line);
        if (!t.empty()) Log(t, LogLevel::Info);
    }
    const std::wstring state =
        CleanVal(Tool::Run(paths_.DeviceInfo(), L"-u " + udid + L" -k ActivationState", 8000, &paths_.Dir()));
    Log(L"[INFO] Activation state now: " + (state.empty() ? L"unknown" : state), LogLevel::Info);
}

bool MainWindow::RunDeactivateInternal() {
    std::wstring udid = detectedUdid_;
    Log(L"[STEP 2] Dispatching MobileActivation deactivation request...", LogLevel::Head);
    if (udid.empty()) {
        const auto probe = QueryDeviceSnapshot();
        udid = probe.udid;
        if (udid.empty()) {
            Log(L"[ERROR] No device connected to deactivate.", LogLevel::Err);
            return false;
        }
    }

    const std::wstring before =
        CleanVal(Tool::Run(paths_.DeviceInfo(), L"-u " + udid + L" -k ActivationState", 5000, &paths_.Dir()));
    if (before == L"Unactivated") {
        Log(L"[INFO] Device already Unactivated - skipping deactivate.", LogLevel::Info);
        Log(L"[VERIFY] Device ActivationState is now: " + before + L" [SUCCESS]", LogLevel::Ok);
        return true;
    }

    const std::wstring deviceHelper = WinUtil::CombinePath(paths_.Dir(), L"device_helper.exe");
    std::wstring output;
    if (WinUtil::FileExists(deviceHelper)) {
        Log(L"Using device_helper.exe device-deactivate (Target UDID: " + udid + L")", LogLevel::Info);
        output = Tool::Run(deviceHelper, L"device-deactivate " + udid, 60000, &paths_.Dir());
    } else if (WinUtil::FileExists(paths_.Actv2())) {
        Log(L"Using actv2.exe (Target UDID: " + udid + L")", LogLevel::Info);
        output = Tool::Run(paths_.Actv2(), L"0 " + udid, 60000, &paths_.Dir());
    } else if (WinUtil::FileExists(paths_.Activate())) {
        Log(L"actv2.exe not found. Falling back to bundled activate.dll...", LogLevel::Warn);
        output = Tool::Run(paths_.Activate(), L"deactivate", 60000, &paths_.Dir());
    } else {
        Log(L"[ERROR] Neither actv2.exe nor activate.dll found in directory.", LogLevel::Err);
        return false;
    }

    for (const auto& l : WinUtil::SplitLines(output)) {
        const std::wstring t = WinUtil::Trim(l);
        if (t.empty()) continue;
        const auto low = Lower(t);
        const LogLevel lvl = (low.find(L"error") != std::wstring::npos || low.find(L"fail") != std::wstring::npos)
                                 ? LogLevel::Err
                                 : (low.find(L"unactivated") != std::wstring::npos || low.find(L"accepted") != std::wstring::npos)
                                       ? LogLevel::Ok
                                       : LogLevel::Info;
        Log(t, lvl);
    }

    const std::wstring after =
        CleanVal(Tool::Run(paths_.DeviceInfo(), L"-u " + udid + L" -k ActivationState", 5000, &paths_.Dir()));
    if (after == L"Unactivated") {
        step2Done_ = true;
        Log(L"[VERIFY] Device ActivationState is now: " + after + L" [SUCCESS]", LogLevel::Ok);
        return true;
    }
    Log(L"[VERIFY] Device ActivationState is: " + (after.empty() ? L"Unknown (device may have rebooted)" : after),
        LogLevel::Err);
    return false;
}

bool MainWindow::RunScriptStep(int step, bool restore, const std::wstring* donorPath, bool step2PrepReboot) {
    if (cancelRequested_) return false;
    Log(L"[STEP " + std::to_wstring(step) + L"] Running MDM bypass...", LogLevel::Head);

    if (!WinUtil::FileExists(paths_.PatchScript())) {
        Log(L"[ERROR] Engine module missing.", LogLevel::Err);
        return false;
    }

    std::map<std::wstring, std::wstring> envExtra;
    envExtra[L"RESTORE"] = restore ? L"1" : L"0";
    envExtra[L"SKIP_RESTART"] = (restore && step == 1) ? L"0" : L"1";
    envExtra[L"VTOOL_SKIP_RECONNECT_WAIT"] = L"1";
    envExtra[L"VTOOL_NO_SUBST"] = L"1";
    if (!detectedUdid_.empty()) envExtra[L"VTOOL_TARGET_UDID"] = detectedUdid_;
    if (step == 2 && step2PrepReboot) envExtra[L"VTOOL_STEP2_PREP_REBOOT"] = L"1";

    std::wstring donor = donorPath ? *donorPath : L"";
    if (donor.empty()) {
        donor = paths_.ResolveBypassDonorPath(
            CleanVal(Tool::Run(paths_.DeviceInfo(), L"-k ProductVersion", 5000, &paths_.Dir())));
    }
    if (!donor.empty()) {
        std::wstring donorId;
        if (paths_.EnsureDonorBesideKit(donor, donorId)) {
            envExtra[L"VTOOL_DONOR_ID"] = donorId;
        } else {
            envExtra[L"DONOR_PATH"] = donor;
        }
    }

    const std::wstring envBlock = BuildEnvironmentBlock(envExtra);
    const std::wstring cmdLine = L"cmd.exe /d /s /c call \"" + paths_.PatchScript() + L"\"";

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE outRd{}, outWr{}, errRd{}, errWr{};
    if (!CreatePipe(&outRd, &outWr, &sa, 0) || !CreatePipe(&errRd, &errWr, &sa, 0)) return false;
    SetHandleInformation(outRd, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(errRd, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = outWr;
    si.hStdError = errWr;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> cmdBuf(cmdLine.begin(), cmdLine.end());
    cmdBuf.push_back(L'\0');

    const BOOL created =
        CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, TRUE,
                       CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED,
                       const_cast<wchar_t*>(envBlock.c_str()), paths_.Dir().c_str(), &si, &pi);
    CloseHandle(outWr);
    CloseHandle(errWr);
    if (!created) {
        CloseHandle(outRd);
        CloseHandle(errRd);
        Log(L"[ERROR] Failed to start cmd.exe process.", LogLevel::Err);
        return false;
    }

    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli{};
        jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli));
        AssignProcessToJobObject(job, pi.hProcess);
    }

    {
        std::lock_guard<std::mutex> lock(procMutex_);
        runningJob_ = job;
        runningScript_ = pi.hProcess;
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);

    std::thread errThread([this, errRd]() {
        char line[1024];
        DWORD readBytes = 0;
        std::string acc;
        while (ReadFile(errRd, line, sizeof(line) - 1, &readBytes, nullptr) && readBytes > 0) {
            acc.append(line, line + readBytes);
            size_t pos = 0;
            while ((pos = acc.find('\n')) != std::string::npos) {
                std::wstring t = WinUtil::Utf8ToWide(acc.substr(0, pos));
                t = WinUtil::Trim(t);
                if (!t.empty()) Log(L"[stderr] " + t, LogLevel::Err);
                acc.erase(0, pos + 1);
            }
        }
        CloseHandle(errRd);
    });

    static const std::wregex udidRx(L"UDID:\\s*([0-9A-Fa-f\\-]{8,})", std::regex_constants::icase);
    static const std::wregex restoreRcRx(L"\\[RC\\]\\s*restore exit=(-?\\d+)", std::regex_constants::icase);
    static const std::wregex pctRx(L"(\\d{1,3})(?:\\.\\d+)?%");

    std::wstring restoreLog;
    int missingPayloads = 0;
    bool sawFailure = false;
    std::optional<int> restoreRc;
    std::wstring lineAcc;
    char buf[4096];
    DWORD read = 0;

    while (!cancelRequested_ && ReadFile(outRd, buf, sizeof(buf) - 1, &read, nullptr) && read > 0) {
        lineAcc += WinUtil::Utf8ToWide(std::string(buf, buf + read));
        size_t pos = 0;
        while ((pos = lineAcc.find_first_of(L"\r\n")) != std::wstring::npos) {
            std::wstring line = WinUtil::Trim(lineAcc.substr(0, pos));
            lineAcc.erase(0, pos + 1);
            if (line.empty()) continue;

            std::wsmatch um;
            if (std::regex_search(line, um, udidRx) && um.size() > 1) detectedUdid_ = um[1].str();
            std::wsmatch rm;
            if (std::regex_search(line, rm, restoreRcRx) && rm.size() > 1) {
                restoreRc = _wtoi(rm[1].str().c_str());
                if (*restoreRc == -211) lastRestoreError_ = -211;
            }

            // Parse real restore percentage (0-100% -> 48%-70%)
            std::wsmatch pm;
            if (restore && std::regex_search(line, pm, pctRx) && pm.size() > 1) {
                const int rawPct = std::clamp(_wtoi(pm[1].str().c_str()), 0, 100);
                const int mapped = 48 + (rawPct * 22 / 100);
                InvokeProgress(mapped, L"Applying MDM bypass profile...");
            }

            restoreLog += line + L'\n';

            const auto low = Lower(line);
            if (low.find(L"could not open") != std::wstring::npos || low.find(L"no such file") != std::wstring::npos ||
                low.find(L"cannot open") != std::wstring::npos || low.find(L"failed to open") != std::wstring::npos ||
                low.find(L"cannot find the path") != std::wstring::npos || low.find(L"sending") != std::wstring::npos ||
                low.find(L"receiving") != std::wstring::npos || low.find(L"copying") != std::wstring::npos ||
                low.find(L"uploaded") != std::wstring::npos || low.find(L"downloading") != std::wstring::npos ||
                low.find(L"file #") != std::wstring::npos) {
                missingPayloads++;
                continue;
            }

            if (low.find(L"[rc]") != std::wstring::npos || low.find(L"exit=") != std::wstring::npos)
                Log(line, LogLevel::Dim);
            else if (line.find(L"Restore Successful") != std::wstring::npos || line.find(L"[OK]") != std::wstring::npos ||
                     line.find(L"device is back") != std::wstring::npos ||
                     line.find(L"Finished Successfully") != std::wstring::npos ||
                     low.find(L"please wait, restoring") != std::wstring::npos)
                Log(line, LogLevel::Ok);
            else if (low.find(L"mismatch") != std::wstring::npos || low.find(L"error") != std::wstring::npos ||
                     low.find(L"failed") != std::wstring::npos) {
                sawFailure = true;
                if (low.find(L"errorcode 211") != std::wstring::npos ||
                    low.find(L"find my iphone") != std::wstring::npos) {
                    lastRestoreError_ = -211;
                }
                Log(line, LogLevel::Err);
            } else if (line.find(L"WARNING") != std::wstring::npos)
                Log(line, LogLevel::Warn);
            else if (low.find(L"[v-tool pro]") != std::wstring::npos || low.find(L"[step") != std::wstring::npos ||
                     low.find(L"udid") != std::wstring::npos || low.find(L"serial") != std::wstring::npos ||
                     low.find(L"donor") != std::wstring::npos || low.find(L"patch") != std::wstring::npos ||
                     low.find(L"reboot") != std::wstring::npos || low.find(L"activation") != std::wstring::npos)
                Log(line, LogLevel::Info);
        }
    }
    CloseHandle(outRd);

    WaitForSingleObject(pi.hProcess, 5000);
    DWORD rc = 1;
    GetExitCodeProcess(pi.hProcess, &rc);
    {
        std::lock_guard<std::mutex> lock(procMutex_);
        if (runningJob_) {
            TerminateJobObject(runningJob_, 0);
            CloseHandle(runningJob_);
            runningJob_ = nullptr;
        }
        if (runningScript_) {
            CloseHandle(runningScript_);
            runningScript_ = nullptr;
        }
    }
    KillLingeringRestoreTools();
    if (errThread.joinable()) errThread.join();

    if (cancelRequested_) return false;

    if (missingPayloads > 0)
        Log(L"[INFO] " + std::to_wstring(missingPayloads) + L" sparse donor payload(s) skipped.", LogLevel::Warn);

    const bool ok = RestoreLooksSuccessful(restoreLog, static_cast<int>(rc), restoreRc, sawFailure);
    if (restore && step == 1 && ok) step1Done_ = true;
    else if (ok) step3Done_ = true;

    UpdateStepperVisuals();
    Log(L"[STEP " + std::to_wstring(step) + L"] Process exited with code " + std::to_wstring(rc) + L".",
        rc == 0 ? LogLevel::Ok : LogLevel::Err);
    return ok;
}

bool MainWindow::RunScriptStepWithRestoreRetries(int step, bool restore, const std::wstring* donorPath, int maxAttempts,
                                                 bool step2PrepReboot) {
    lastRestoreError_ = 0;
    for (int attempt = 0; attempt < maxAttempts; ++attempt) {
        if (cancelRequested_) return false;
        if (attempt > 0) {
            if (lastRestoreError_ == -211) return false;
            InvokeProgress(42, L"Retrying USB connection...");
            Log(L"[STEP " + std::to_wstring(step) + L"] Reconnecting (" + std::to_wstring(attempt + 1) +
                    L"/" + std::to_wstring(maxAttempts) + L")...",
                LogLevel::Warn);
            PrepUsbStackForRestore(true);
            if (!SleepCancelable(4000 + attempt * 1500)) return false;
            WaitForUsbAfterRestore(detectedUdid_, 45, 42);
            if (cancelRequested_) return false;
        } else if (restore && step == 2) {
            PrepUsbStackForRestore(true);
            if (!SleepCancelable(8000)) return false;
        }
        if (RunScriptStep(step, restore, donorPath, step == 2 && step2PrepReboot)) return true;
    }
    return false;
}
