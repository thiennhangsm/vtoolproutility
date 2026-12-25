#pragma once

#include "DeviceSnapshot.h"
#include "Theme.h"
#include "ToolPaths.h"
#include "VToolServices.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include <windows.h>

namespace Gdiplus {
class Bitmap;
class Graphics;
}

class MainWindow {
public:
    MainWindow();
    ~MainWindow();

    bool Create(int showCmd);
    HWND Hwnd() const { return hwnd_; }

private:
    enum class BannerKind { None, Info, Error, Success };
    enum class ServiceMode { HiddenIos18_26 = 0, HiddenIos27 = 1, HiddenMdm = 2, Ramdisk = 3 };

    static LRESULT CALLBACK WndProcStatic(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT WndProc(UINT msg, WPARAM wp, LPARAM lp);

    void LayoutUi();
    void RegisterWindowClasses(HINSTANCE inst);
    void CreateChildControls(HINSTANCE inst);
    void LoadImages();
    void StartTimers();
    void StopTimers();
    void RedrawUi();

    void Log(const std::wstring& msg, LogLevel lvl = LogLevel::Info);
    void PumpLogs();
    void SetProgress(int value, const wchar_t* status = nullptr);
    void AdvanceProgressFromLog(const std::wstring& msg);
    void SetBanner(BannerKind kind, const std::wstring& text);
    void RefreshBanner();
    void RefreshActionButtons();
    void UpdateStepperVisuals();
    void SetStartButtonEnabled(bool enabled);
    void SetDeviceConnectedState(bool connected);
    void UpdateDeviceUi(const DeviceSnapshot& snap, bool verbose);
    void RefreshSerialRow(const DeviceSnapshot& snap);
    void CopySerialToClipboard();

    void TriggerDeviceRefreshAsync(bool verbose);
    void TriggerSerialCheckAsync(const std::wstring& serial);
    DeviceSnapshot QueryDeviceSnapshot();
    bool EnsureSerialAuthorized(const DeviceSnapshot& snap);
    void PostErrorStatus(const std::wstring& msg);

    void StartRemoveMdmClicked();
    void InstallAppClicked();
    void KillAndCleanClicked();
    void GuardAction(void (MainWindow::*action)());
    void RunStartRemoveMdm();
    void RunStartHidden();
    void RunStartRamdiskUtility();
    uint32_t SelectedHideMask() const;
    void SetServiceMode(ServiceMode mode);
    void RunFinishActivation();
    void RunFinishWithoutRestore();
    bool RunDeactivateInternal();
    bool RunScriptStep(int step, bool restore, const std::wstring* donorPath = nullptr, bool step2PrepReboot = false);
    bool RunScriptStepWithRestoreRetries(int step, bool restore, const std::wstring* donorPath = nullptr,
                                         int maxAttempts = 5, bool step2PrepReboot = false);

    void RebootDevice(const wchar_t* reason);
    static int KillLingeringRestoreTools();
    void CleanStagingFolder();
    static void PrepUsbStackForRestore(bool restartAppleMobileDeviceService);
    void RebootAndWaitForBackupService(const std::wstring& udid);
    bool DeviceUsbReachable(const std::wstring& udid);
    bool WaitForUsbAfterRestore(const std::wstring& udid, int waitSeconds, int basePct = 78);
    void WaitForDeviceAfterRestore(const std::wstring& udid);
    void TryActivateDevice(const std::wstring& udid);

    void OnShown();
    void KillRunningScript();
    bool SleepCancelable(int totalMs);
    void InvokeProgress(int value, std::wstring status);
    void ApplyProgressUi(int value, const std::wstring& status, bool allowStatus);
    int ShowStep1MessageBox(const std::wstring& text);

    void PaintAll(HDC hdc, const RECT& client);
    void DrawAnimatedLogo(Gdiplus::Graphics& g, float x, float y, float scale);
    void DrawStartButton(Gdiplus::Graphics& g, const RECT& rc, bool hover, bool enabled);
    void DrawInstallAppButton(Gdiplus::Graphics& g, const RECT& rc, bool hover, bool enabled);
    void DrawKillButton(Gdiplus::Graphics& g, const RECT& rc, bool hover);
    void DrawCopyButton(Gdiplus::Graphics& g, const RECT& rc, bool hover);
    void OnLButtonDown(int x, int y);
    bool IsSerialLocked() const;
    bool ShouldShowLicenseMask() const;
    std::wstring SelectedHideSummary() const;

    HWND hwnd_ = nullptr;
    HWND hwndBtnStart_ = nullptr;
    HWND hwndBtnInstallApp_ = nullptr;
    HWND hwndBtnKill_ = nullptr;
    HWND hwndCopySerial_ = nullptr;

    ToolPaths paths_;

    std::unique_ptr<Gdiplus::Bitmap> logoBitmap_;
    std::unique_ptr<Gdiplus::Bitmap> phoneBitmap_;

    // UI display state (painted directly — zero overlapping STATICs)
    std::wstring valModel_ = L"-";
    std::wstring valIos_ = L"-";
    std::wstring valImei_ = L"-";
    std::wstring valSerial_ = L"-";
    std::wstring valSerialTag_;
    std::wstring valEcid_ = L"-";
    std::wstring valStatus_ = L"OFFLINE";
    std::wstring barLeftText_ = L"Device Disconnected";

    std::wstring detectedUdid_;
    std::wstring checkedSerial_;
    std::optional<SerialCheckOutcome> serialOutcome_;
    bool serialOk_ = false;

    std::atomic<bool> isPolling_{false};
    std::atomic<bool> serialChecking_{false};
    std::atomic<bool> busy_{false};
    std::atomic<bool> cancelRequested_{false};
    std::atomic<bool> kitDownloading_{false};
    std::chrono::steady_clock::time_point lastSerialCheck_{};
    std::chrono::steady_clock::time_point animStart_ = std::chrono::steady_clock::now();
    bool step1Done_ = false;
    bool step2Done_ = false;
    bool step3Done_ = false;
    bool appInstallDone_ = false;
    bool startAllowed_ = true;
    bool updateRequired_ = false;
    bool deviceConnected_ = false;
    std::wstring lastCompletedSummary_;

    std::optional<DeviceSnapshot> runSnap_;
    std::optional<DeviceSnapshot> lastSnap_;

    BannerKind bannerKind_ = BannerKind::None;
    std::wstring bannerText_;

    int progressValue_ = 0;
    int lastRestoreError_ = 0;
    std::wstring statusText_ = L"Waiting for device...";
    std::wstring lastErrorStatus_;
    std::wstring updateBanner_;
    bool statusIsError_ = false;
    std::wstring btnText_ = L"Start Now";

    ServiceMode serviceMode_ = ServiceMode::HiddenMdm;
    bool hideTweaks_[6] = {false, false, true, true, false, true};
    int ramdiskActionIdx_ = 0;
    RECT serviceRowRects_[4]{};
    RECT hideOptRects_[6]{};
    RECT ramdiskOptRects_[4]{};
    RECT bannerCopyRect_{};
    RECT maskCopyRect_{};
    RECT maskCheckRect_{};
    std::chrono::steady_clock::time_point maskCopiedUntil_{};

    std::mutex procMutex_;
    HANDLE runningScript_ = nullptr;
    HANDLE runningJob_ = nullptr;
    std::thread worker_;

    mutable std::mutex progressMutex_;
    int pendingProgress_ = -1;
    std::wstring pendingStatus_;
    bool progressScheduled_ = false;

    mutable std::mutex logMutex_;
    std::deque<std::pair<LogLevel, std::wstring>> logQueue_;
    int logLines_ = 0;

    static constexpr UINT kTimerPoll = 1;
    static constexpr UINT kTimerLog = 2;
    static constexpr UINT kTimerProgress = 3;
    static constexpr UINT kTimerAnim = 4;
    static constexpr int kPollMs = 3000;
    static constexpr int kLogMs = 60;
    static constexpr int kProgressMs = 350;
    static constexpr int kAnimMs = 33;

    static constexpr UINT WM_APP_DEVICE_SNAP = WM_APP + 1;
    static constexpr UINT WM_APP_SERIAL_DONE = WM_APP + 2;
    static constexpr UINT WM_APP_INVOKE_PROGRESS = WM_APP + 3;
    static constexpr UINT WM_APP_UI_DEVICE = WM_APP + 4;
    static constexpr UINT WM_APP_KIT_DONE = WM_APP + 6;
    static constexpr UINT WM_APP_STEP1_PROMPT = WM_APP + 10;
    static constexpr UINT WM_APP_OP_COMPLETE = WM_APP + 11;
    static constexpr UINT WM_APP_FINISH_POPUP = WM_APP + 12;
    static constexpr UINT WM_APP_STATUS_ERROR = WM_APP + 13;
    static constexpr UINT WM_APP_AUTOSIGN_FLOW = WM_APP + 14;
    static constexpr UINT WM_APP_UPDATE_NOTICE = WM_APP + 15;
};
