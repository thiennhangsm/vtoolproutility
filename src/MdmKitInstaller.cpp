#include "MdmKitInstaller.h"

#include "AppPaths.h"
#include "HttpClient.h"
#include "resource.h"
#include "WinUtil.h"
#include "ZipUtil.h"

#include <filesystem>
#include <fstream>
#include <vector>

namespace {

std::mutex g_gate;
std::shared_future<bool> g_inflight;

bool IsJunkKitName(const std::wstring& name) {
    return WinUtil::IEquals(name, L"download") || WinUtil::IEquals(name, L"assets") || WinUtil::IEquals(name, L"unpack");
}

void CopyFiles(const std::wstring& src, const std::wstring& dest) {
    WinUtil::EnsureDirectory(dest);
    WIN32_FIND_DATAW fd{};
    const auto pattern = WinUtil::CombinePath(src, L"*");
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::wstring name = fd.cFileName;
        if (WinUtil::IEquals(name, L"VTOOL-MDM-BYPASS.bat") || WinUtil::IEquals(name, L"KRATIUS-MDM-BYPASS.bat")) continue;
        if (IsJunkKitName(name)) continue;
        CopyFileW(WinUtil::CombinePath(src, name).c_str(), WinUtil::CombinePath(dest, name).c_str(), FALSE);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

void CopyDirectory(const std::wstring& src, const std::wstring& dest) {
    WinUtil::EnsureDirectory(dest);
    WIN32_FIND_DATAW fd{};
    const auto pattern = WinUtil::CombinePath(src, L"*");
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        const auto from = WinUtil::CombinePath(src, fd.cFileName);
        const auto to = WinUtil::CombinePath(dest, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            CopyDirectory(from, to);
        else
            CopyFileW(from.c_str(), to.c_str(), FALSE);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

std::wstring BatBackupPath(const std::wstring& kitDir) {
    return WinUtil::CombinePath(kitDir, L"VTOOL-MDM-BYPASS.bat.local");
}

void PreserveLocalBypassBat(const std::wstring& kitDir) {
    const auto bat = WinUtil::CombinePath(kitDir, L"VTOOL-MDM-BYPASS.bat");
    if (WinUtil::FileExists(bat)) CopyFileW(bat.c_str(), BatBackupPath(kitDir).c_str(), FALSE);
}

void RestoreLocalBypassBat(const std::wstring& kitDir) {
    const auto backup = BatBackupPath(kitDir);
    const auto bat = WinUtil::CombinePath(kitDir, L"VTOOL-MDM-BYPASS.bat");
    if (WinUtil::FileExists(backup)) {
        CopyFileW(backup.c_str(), bat.c_str(), FALSE);
        return;
    }
    AppPaths::WriteEmbeddedBat(kitDir);
}

bool KitRootLooksReady(const std::wstring& root) {
    return WinUtil::DirectoryExists(WinUtil::CombinePath(root, L"backup")) &&
           (WinUtil::DirectoryExists(WinUtil::CombinePath(root, L"native")) ||
            WinUtil::FileExists(WinUtil::CombinePath(root, L"sys.temp.dll")) ||
            WinUtil::FileExists(WinUtil::CombinePath(root, L"deviceinfo.dll")));
}

std::wstring FindKitRoot(const std::wstring& unpackDir) {
    if (KitRootLooksReady(unpackDir)) return unpackDir;
    try {
        for (auto& entry : std::filesystem::recursive_directory_iterator(unpackDir)) {
            if (!entry.is_directory()) continue;
            if (KitRootLooksReady(entry.path().wstring())) return entry.path().wstring();
        }
    } catch (...) {
    }
    return {};
}

void InstallKitTree(const std::wstring& kitRoot, const std::wstring& kitDir, const MdmKitInstaller::LogFn& log) {
    const auto native = WinUtil::CombinePath(kitRoot, L"native");
    if (WinUtil::DirectoryExists(native))
        CopyFiles(native, kitDir);
    else
        CopyFiles(kitRoot, kitDir);

    const auto backupSrc = WinUtil::CombinePath(kitRoot, L"backup");
    const auto backupDst = WinUtil::CombinePath(kitDir, L"backup");
    if (WinUtil::DirectoryExists(backupSrc)) {
        WinUtil::EnsureDirectory(backupDst);
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileW((WinUtil::CombinePath(backupSrc, L"*")).c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || wcscmp(fd.cFileName, L".") == 0 ||
                    wcscmp(fd.cFileName, L"..") == 0)
                    continue;
                CopyDirectory(WinUtil::CombinePath(backupSrc, fd.cFileName),
                              WinUtil::CombinePath(backupDst, fd.cFileName));
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    if (log) log(L"[KIT] Installed native tools and donor backups into ref\\");
}

bool DownloadZipToMemory(std::vector<uint8_t>& zipBytes, const MdmKitInstaller::ProgressFn& progress,
                         const MdmKitInstaller::LogFn& log) {
    zipBytes.clear();
    HttpClient http(480);
    for (size_t i = 0; i < MdmKitInstaller::KitUrlCount; ++i) {
        const wchar_t* url = MdmKitInstaller::KitUrls[i];
        if (log) log(std::wstring(L"[KIT] Background download (RAM buffer): ") + url);
        if (progress) progress(10, L"Downloading MDM kit...");
        const auto onPct = [&](int p) {
            if (progress) progress(p, L"Downloading MDM kit...");
        };
        if (http.DownloadToMemory(url, zipBytes, L"V-Tool Pro Windows", onPct) &&
            ZipLooksUsableBytes(zipBytes)) {
            if (log) {
                wchar_t buf[128];
                swprintf_s(buf, L"[KIT] Buffered %zu MB in memory", zipBytes.size() / (1024 * 1024));
                log(buf);
            }
            if (progress) progress(26, L"Download complete");
            return true;
        }
        zipBytes.clear();
        if (log) log(L"[KIT] Download failed for URL.");
    }
    return false;
}

} // namespace

const wchar_t* const MdmKitInstaller::KitUrls[] = {
    L"https://auto-dns-hacmac.jonson-server.workers.dev/v1/mdm/kit",
};
const size_t MdmKitInstaller::KitUrlCount = std::size(MdmKitInstaller::KitUrls);

bool MdmKitInstaller::KitLooksReady(const std::wstring& kitDir) {
    if (kitDir.empty() || !WinUtil::DirectoryExists(kitDir)) return false;
    const bool restore = WinUtil::FileExists(WinUtil::CombinePath(kitDir, L"sys.temp.dll")) ||
                         WinUtil::FileExists(WinUtil::CombinePath(kitDir, L"idevicebackup2.exe"));
    const bool info = WinUtil::FileExists(WinUtil::CombinePath(kitDir, L"deviceinfo.dll"));
    const bool donor =
        WinUtil::FileExists(WinUtil::CombinePath(kitDir, L"backup\\00008030-0015701611FA802E\\Manifest.plist")) ||
        WinUtil::FileExists(WinUtil::CombinePath(kitDir, L"backup\\00008101-001270340110801E\\Manifest.plist"));
    return restore && info && donor;
}

std::future<bool> MdmKitInstaller::EnsureKitAsync(const std::wstring& kitDir, ProgressFn progress, LogFn log) {
    std::lock_guard lock(g_gate);
    if (g_inflight.valid() && g_inflight.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return std::async(std::launch::deferred, [f = g_inflight]() { return f.get(); });
    auto task = std::async(std::launch::async, [kitDir, progress, log]() { return EnsureKit(kitDir, progress, log); });
    g_inflight = task.share();
    return task;
}

bool MdmKitInstaller::EnsureKit(const std::wstring& kitDir, ProgressFn progress, LogFn log) {
    WinUtil::EnsureDirectory(kitDir);
    AppPaths::WriteEmbeddedBat(kitDir);
    AppPaths::RemoveUserVisibleJunk(kitDir);
    PreserveLocalBypassBat(kitDir);

    const auto zipPath = WinUtil::CombinePath(AppPaths::CacheDirectory(), L"universal_mdm.zip");
    wchar_t tempPath[MAX_PATH]{};
    GetTempPathW(MAX_PATH, tempPath);
    const auto unpackDir = WinUtil::CombinePath(tempPath, L"VTOOL-PRO-MDM-BYPASS-unpack");

    if (KitLooksReady(kitDir)) {
        if (log) log(L"[INIT] Workspace ready.");
        RestoreLocalBypassBat(kitDir);
        return true;
    }

    std::vector<uint8_t> zipBytes;
    if (AppPaths::LoadResourceBytes(IDR_REF_KIT_ZIP, zipBytes) && ZipLooksUsableBytes(zipBytes)) {
        if (log) log(L"[INIT] Preparing workspace...");
        if (progress) progress(18, L"Preparing workspace...");
        if (ExtractZipFromMemory(zipBytes, kitDir)) {
            zipBytes.clear();
            zipBytes.shrink_to_fit();
            RestoreLocalBypassBat(kitDir);
            AppPaths::WriteVcRuntimes(kitDir);
            AppPaths::RemoveUserVisibleJunk(kitDir);
            const bool ready = KitLooksReady(kitDir);
            if (log) log(ready ? L"[INIT] Workspace ready." : L"[INIT] Workspace incomplete.");
            if (progress) progress(ready ? 45 : 30, ready ? L"Workspace ready" : L"Workspace incomplete");
            if (ready) return true;
        }
        zipBytes.clear();
        zipBytes.shrink_to_fit();
    }

    if (!DownloadZipToMemory(zipBytes, progress, log)) {
        if (ZipLooksUsable(zipPath)) {
            if (log) log(L"[KIT] Using cached zip on disk (fallback).");
            if (progress) progress(22, L"Using cached MDM zip...");
            std::ifstream f(zipPath, std::ios::binary);
            f.seekg(0, std::ios::end);
            const auto sz = f.tellg();
            f.seekg(0);
            if (sz > 0) {
                zipBytes.resize(static_cast<size_t>(sz));
                f.read(reinterpret_cast<char*>(zipBytes.data()), sz);
            }
        }
    }
    WinUtil::DeleteFileIfExists(zipPath);
    WinUtil::DeleteFileIfExists(zipPath + L".part");

    if (!ZipLooksUsableBytes(zipBytes)) {
        RestoreLocalBypassBat(kitDir);
        return KitLooksReady(kitDir);
    }
    zipBytes.shrink_to_fit();

    if (progress) progress(28, L"Extracting MDM kit...");
    if (log) log(L"[KIT] Extracting from RAM buffer...");
    WinUtil::DeleteDirectoryRecursive(unpackDir);
    WinUtil::EnsureDirectory(unpackDir);
    if (!ExtractZipFromMemory(zipBytes, unpackDir)) {
        if (log) log(L"[KIT] Extract failed.");
        zipBytes.clear();
        zipBytes.shrink_to_fit();
        RestoreLocalBypassBat(kitDir);
        return KitLooksReady(kitDir);
    }
    zipBytes.clear();
    zipBytes.shrink_to_fit();

    const auto kitRoot = FindKitRoot(unpackDir);
    if (kitRoot.empty()) {
        if (log) log(L"[KIT] Zip did not contain backup\\ and native\\ restore files.");
        RestoreLocalBypassBat(kitDir);
        return KitLooksReady(kitDir);
    }

    if (progress) progress(38, L"Installing MDM kit into ref...");
    InstallKitTree(kitRoot, kitDir, log);
    RestoreLocalBypassBat(kitDir);
    AppPaths::RemoveUserVisibleJunk(kitDir);
    WinUtil::DeleteDirectoryRecursive(unpackDir);

    const bool ok = KitLooksReady(kitDir);
    if (log) log(ok ? L"[KIT] MDM kit installed." : L"[KIT] MDM kit is still incomplete after extract.");
    if (progress) progress(ok ? 45 : 38, ok ? L"MDM kit ready" : L"MDM kit incomplete");
    return ok;
}