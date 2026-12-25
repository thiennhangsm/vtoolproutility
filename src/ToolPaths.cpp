#include "ToolPaths.h"

#include "AppPaths.h"
#include "WinUtil.h"

#include <algorithm>
#include <set>

namespace {
constexpr wchar_t KitFolder[] = L"ref";
constexpr wchar_t PatchScriptName[] = L"VTOOL-MDM-BYPASS.bat";
} // namespace

ToolPaths::ToolPaths(const std::wstring& baseDir) : dir_(ResolveKitDirectory(baseDir)) {
    WinUtil::EnsureDirectory(dir_);
    AppPaths::WriteEmbeddedBat(dir_);
    AppPaths::WriteVcRuntimes(dir_);
    AppPaths::MirrorRuntimeDlls(dir_);
    AppPaths::RemoveUserVisibleJunk(dir_);
}

std::wstring ToolPaths::ResolveKitDirectory(const std::wstring& startDir) {
    (void)startDir;
    return AppPaths::KitDirectory();
}

std::wstring ToolPaths::DeviceInfo() const { return WinUtil::CombinePath(dir_, L"deviceinfo.dll"); }
std::wstring ToolPaths::Plist() const { return WinUtil::CombinePath(dir_, L"plist.dll"); }
std::wstring ToolPaths::Restore() const { return WinUtil::CombinePath(dir_, L"sys.temp.dll"); }
std::wstring ToolPaths::Restart() const { return WinUtil::CombinePath(dir_, L"finish.dll"); }
std::wstring ToolPaths::Activate() const { return WinUtil::CombinePath(dir_, L"activate.dll"); }
std::wstring ToolPaths::Actv2() const { return WinUtil::CombinePath(dir_, L"actv2.exe"); }

std::wstring ToolPaths::PatchScript() const {
    return WinUtil::CombinePath(dir_, PatchScriptName);
}

std::wstring ToolPaths::DonorUdid() const {
    if (WinUtil::DirectoryExists(WinUtil::CombinePath(dir_, L"backup\\00008101-001270340110801E")) ||
        WinUtil::DirectoryExists(WinUtil::CombinePath(dir_, L"00008101-001270340110801E")))
        return L"00008101-001270340110801E";
    return L"00008030-0015701611FA802E";
}

std::wstring ToolPaths::Donor() const {
    const auto inBackup = WinUtil::CombinePath(dir_, L"backup\\" + DonorUdid());
    if (WinUtil::DirectoryExists(inBackup)) return inBackup;
    return WinUtil::CombinePath(dir_, DonorUdid());
}

int ToolPaths::MajorIosVersion(const std::wstring& ios) {
    if (ios.empty()) return 0;
    const size_t dot = ios.find(L'.');
    const auto part = ios.substr(0, dot == std::wstring::npos ? ios.size() : dot);
    try {
        return std::stoi(part);
    } catch (...) {
        return 0;
    }
}

std::vector<std::wstring> ToolPaths::DonorIdsForDevice(const std::wstring& productVersion) {
    std::vector<std::wstring> ids;
    const int major = MajorIosVersion(productVersion);
    if (major >= 27) {
        ids.push_back(Ios27DonorId);
    } else if (major >= 26) {
        ids.push_back(DefaultDonorId);
        ids.push_back(LegacyDonorId);
    } else if (major > 0) {
        ids.push_back(LegacyDonorId);
    } else {
        ids.push_back(LegacyDonorId);
        ids.push_back(DefaultDonorId);
        ids.push_back(Ios27DonorId);
    }
    std::vector<std::wstring> dedup;
    for (const auto& id : ids) {
        bool found = false;
        for (const auto& d : dedup) {
            if (_wcsicmp(id.c_str(), d.c_str()) == 0) {
                found = true;
                break;
            }
        }
        if (!found) dedup.push_back(id);
    }
    return dedup;
}

std::wstring ToolPaths::ResolveBypassDonorPath(const std::wstring& productVersion) const {
    std::vector<std::wstring> roots;
    wchar_t envBuf[32767]{};
    if (GetEnvironmentVariableW(L"VTOOL_FINISH_BACKUP_ROOT", envBuf, static_cast<DWORD>(std::size(envBuf))) > 0)
        roots.emplace_back(envBuf);
    roots.push_back(WinUtil::CombinePath(dir_, L"backup"));
    roots.push_back(dir_);

    for (const auto& donorId : DonorIdsForDevice(productVersion)) {
        for (const auto& root : roots) {
            const auto donor = WinUtil::CombinePath(root, donorId);
            if (WinUtil::FileExists(WinUtil::CombinePath(donor, L"Manifest.plist"))) return donor;
        }
    }
    return {};
}

std::wstring ToolPaths::ResolveFinishActivationDonorPath(const std::wstring& productVersion) const {
    return ResolveBypassDonorPath(productVersion);
}

bool ToolPaths::EnsureDonorBesideKit(const std::wstring& donorPathAbs, std::wstring& outDonorId) const {
    outDonorId = WinUtil::GetFileName(donorPathAbs);
    while (!outDonorId.empty() && (outDonorId.back() == L'\\' || outDonorId.back() == L'/')) outDonorId.pop_back();
    const auto destDir = WinUtil::CombinePath(dir_, L"backup\\" + outDonorId);
    wchar_t srcBuf[MAX_PATH]{};
    wchar_t destBuf[MAX_PATH]{};
    GetFullPathNameW(donorPathAbs.c_str(), MAX_PATH, srcBuf, nullptr);
    GetFullPathNameW(destDir.c_str(), MAX_PATH, destBuf, nullptr);
    if (_wcsicmp(srcBuf, destBuf) == 0)
        return WinUtil::FileExists(WinUtil::CombinePath(destDir, L"Manifest.plist"));
    if (WinUtil::FileExists(WinUtil::CombinePath(destDir, L"Manifest.plist"))) return true;
    if (!WinUtil::FileExists(WinUtil::CombinePath(donorPathAbs, L"Manifest.plist"))) return false;

    WinUtil::EnsureDirectory(destDir);
    std::wstring cmd = L"/E /NFL /NDL /NJH /NJS /NC /NS /NP \"" + donorPathAbs + L"\" \"" + destDir + L"\"";
    std::wstring robocopy = L"robocopy " + cmd;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> buf(robocopy.begin(), robocopy.end());
    buf.push_back(L'\0');
    if (CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 600000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    return WinUtil::FileExists(WinUtil::CombinePath(destDir, L"Manifest.plist"));
}