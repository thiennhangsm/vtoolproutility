#include "AppPaths.h"

#include "WinUtil.h"
#include "resource.h"

#include <shlobj.h>

#include <fstream>
#include <vector>

namespace KitLayout {
constexpr wchar_t FolderName[] = L"ref";
constexpr wchar_t PatchScriptName[] = L"VTOOL-MDM-BYPASS.bat";
} // namespace KitLayout

namespace AppPaths {

std::wstring ExeDirectory() { return WinUtil::GetExeDirectory(); }

std::wstring KitDirectory() { return WinUtil::CombinePath(LocalData(), KitLayout::FolderName); }

std::wstring LocalData() {
    wchar_t path[MAX_PATH]{};
    SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, path);
    auto dir = WinUtil::CombinePath(path, L"VTOOL-PRO-MDM-BYPASS");
    WinUtil::EnsureDirectory(dir);
    return dir;
}

std::wstring CacheDirectory() {
    auto dir = WinUtil::CombinePath(LocalData(), L"cache");
    WinUtil::EnsureDirectory(dir);
    return dir;
}

std::wstring StartupLog() { return WinUtil::CombinePath(LocalData(), L"startup.log"); }

bool LoadResourceBytes(int resourceId, std::vector<unsigned char>& out) {
    out.clear();
    HMODULE mod = GetModuleHandleW(nullptr);
    HRSRC res = FindResourceW(mod, MAKEINTRESOURCEW(resourceId), RT_RCDATA);
    if (!res) return false;
    HGLOBAL loaded = LoadResource(mod, res);
    if (!loaded) return false;
    DWORD size = SizeofResource(mod, res);
    void* data = LockResource(loaded);
    if (!data || size == 0) return false;
    auto* bytes = static_cast<const unsigned char*>(data);
    out.assign(bytes, bytes + size);
    return true;
}

bool LoadResourceToFile(int resourceId, const std::wstring& destPath) {
    if (WinUtil::FileExists(destPath)) return true;
    std::vector<unsigned char> bytes;
    if (!LoadResourceBytes(resourceId, bytes)) return false;
    WinUtil::EnsureDirectory(WinUtil::CombinePath(destPath, L".."));
    std::ofstream f(destPath, std::ios::binary);
    if (!f) return false;
    f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return f.good();
}

void WriteEmbeddedBat(const std::wstring& kitDir) {
    WinUtil::EnsureDirectory(kitDir);
    auto dest = WinUtil::CombinePath(kitDir, KitLayout::PatchScriptName);
    std::vector<unsigned char> bytes;
    if (!LoadResourceBytes(IDR_BAT_BYPASS, bytes)) return;
    std::ofstream f(dest, std::ios::binary | std::ios::trunc);
    if (f) f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

void WriteVcRuntimes(const std::wstring& kitDir) {
    struct Item {
        int id;
        const wchar_t* name;
    };
    const Item items[] = {
        {IDR_VCRUNTIME140, L"vcruntime140.dll"},
        {IDR_VCRUNTIME140_1, L"vcruntime140_1.dll"},
        {IDR_MSVCP140, L"msvcp140.dll"},
        {IDR_MSVCP140_2, L"msvcp140_2.dll"},
        {IDR_MSVCP140_CODECVT, L"msvcp140_codecvt_ids.dll"},
    };
    for (const auto& item : items) {
        auto dest = WinUtil::CombinePath(kitDir, item.name);
        if (!WinUtil::FileExists(dest)) LoadResourceToFile(item.id, dest);
    }
}

void MirrorRuntimeDlls(const std::wstring& kitDir) {
    std::wstring pattern = WinUtil::CombinePath(ExeDirectory(), L"*.dll");
    WIN32_FIND_DATAW fd{};
    const HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    const auto targets = {kitDir, WinUtil::CombinePath(kitDir, L"native")};
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::wstring name = fd.cFileName;
        if (name.size() >= 5 && _wcsicmp(name.c_str() + name.size() - 5, L"d.dll") == 0) continue;
        for (const auto& target : targets) {
            WinUtil::EnsureDirectory(target);
            auto dest = WinUtil::CombinePath(target, name);
            if (!WinUtil::FileExists(dest)) {
                auto src = WinUtil::CombinePath(ExeDirectory(), name);
                CopyFileW(src.c_str(), dest.c_str(), TRUE);
            }
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

void RemoveUserVisibleJunk(const std::wstring& kitDir) {
    for (const wchar_t* name : {L"download", L"assets", L"unpack"}) {
        WinUtil::DeleteDirectoryRecursive(WinUtil::CombinePath(kitDir, name));
        WinUtil::DeleteDirectoryRecursive(WinUtil::CombinePath(ExeDirectory(), name));
    }
    for (const wchar_t* name :
         {L"V-Tool-Pro-MDM-Bypass.deps.json", L"V-Tool-Pro-MDM-Bypass.runtimeconfig.json",
          L"i-Activator-MDM-Bypass.deps.json", L"i-Activator-MDM-Bypass.runtimeconfig.json",
          L"V-Tool-MDM-Bypass.deps.json", L"V-Tool-MDM-Bypass.runtimeconfig.json", L"KRATIUS-MDM-BYPASS.deps.json",
          L"KRATIUS-MDM-BYPASS.runtimeconfig.json", L"KRATIUS-MDM-BYPASS.bat", L"KRATIUS-MDM-BYPASS.bat.local",
          L"startup.log"}) {
        WinUtil::DeleteFileIfExists(WinUtil::CombinePath(ExeDirectory(), name));
        WinUtil::DeleteFileIfExists(WinUtil::CombinePath(kitDir, name));
    }
}

} // namespace AppPaths