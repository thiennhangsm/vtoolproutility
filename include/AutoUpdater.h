#pragma once

#include <functional>
#include <string>

namespace AutoUpdater {

struct ExeUpdateInfo {
    bool available = false;
    std::wstring latestVersion;
    std::wstring downloadUrl;
    std::wstring expectedSha256;
};

// Checks vtoolpro.com (/v1/u?service=697&version=...) for a newer EXE version.
ExeUpdateInfo CheckExeUpdate(const std::wstring& currentVersion);

// Downloads the new EXE (or ZIP containing EXE), verifies SHA-256 if provided, stages self-replace, and launches it.
// Returns true if updater script was launched (caller should close the app immediately).
bool DownloadAndApplyExeUpdate(const std::wstring& downloadUrl,
                               const std::wstring& expectedSha256,
                               const std::function<void(int pct, const std::wstring& status)>& onProgress);

// Checks /v1/ipa?slot=pc and updates %LOCALAPPDATA%\VToolProMD\V-Tool Hidden Pro.ipa if changed.
// Returns true if cache is up-to-date or updated; outCachePath receives the cached IPA path if present.
bool SyncIpaCache(std::wstring& outCachePath,
                  const std::function<void(const std::wstring& msg)>& onLog = {});

} // namespace AutoUpdater
