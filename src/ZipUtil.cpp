#include "ZipUtil.h"

#include "WinUtil.h"

#include <fstream>
#include <vector>
#include <shlobj.h>
#include <shldisp.h>

bool ZipLooksUsable(const std::wstring& zipPath) {
    if (!WinUtil::FileExists(zipPath)) return false;
    if (WinUtil::GetFileSize(zipPath) < 1024 * 1024) return false;
    std::ifstream f(zipPath, std::ios::binary);
    if (!f) return false;
    char magic[4]{};
    f.read(magic, 4);
    return magic[0] == 'P' && magic[1] == 'K';
}

bool ZipLooksUsableBytes(const std::vector<uint8_t>& data) {
    return data.size() >= 1024u * 1024u && data[0] == 'P' && data[1] == 'K';
}

bool ExtractZipFromMemory(const std::vector<uint8_t>& data, const std::wstring& destDir) {
    if (!ZipLooksUsableBytes(data)) return false;
    wchar_t tempPath[MAX_PATH]{};
    wchar_t tempFile[MAX_PATH]{};
    if (GetTempPathW(MAX_PATH, tempPath) == 0) return false;
    if (GetTempFileNameW(tempPath, L"MDM", 0, tempFile) == 0) return false;
    DeleteFileW(tempFile);
    const std::wstring tempZip = std::wstring(tempFile) + L".zip";
    {
        std::ofstream out(tempZip, std::ios::binary);
        if (!out) {
            DeleteFileW(tempZip.c_str());
            return false;
        }
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    }
    const bool ok = ExtractZipToDirectory(tempZip, destDir);
    DeleteFileW(tempZip.c_str());
    return ok;
}

bool ExtractZipToDirectory(const std::wstring& zipPath, const std::wstring& destDir) {
    WinUtil::EnsureDirectory(destDir);

    // Fast, reliable extraction using Windows 10/11 built-in tar.exe (handles 2700+ files cleanly without Shell UI)
    {
        std::wstring cmd = L"tar.exe -xf \"" + zipPath + L"\" -C \"" + destDir + L"\"";
        std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
        cmdBuf.push_back(L'\0');
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi{};
        if (CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si,
                           &pi)) {
            WaitForSingleObject(pi.hProcess, 120000);
            DWORD rc = 1;
            GetExitCodeProcess(pi.hProcess, &rc);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            if (rc == 0 && WinUtil::FileExists(WinUtil::CombinePath(destDir, L"deviceinfo.dll"))) {
                return true;
            }
        }
    }

    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool needUninit = SUCCEEDED(hr);

    IShellDispatch* shell = nullptr;
    hr = CoCreateInstance(CLSID_Shell, nullptr, CLSCTX_INPROC_SERVER, IID_IShellDispatch, (void**)&shell);
    if (FAILED(hr) || !shell) {
        if (needUninit) CoUninitialize();
        return false;
    }

    VARIANT vZip{};
    VariantInit(&vZip);
    vZip.vt = VT_BSTR;
    vZip.bstrVal = SysAllocString(zipPath.c_str());

    Folder* zipFolder = nullptr;
    hr = shell->NameSpace(vZip, &zipFolder);
    VariantClear(&vZip);
    if (FAILED(hr) || !zipFolder) {
        shell->Release();
        if (needUninit) CoUninitialize();
        return false;
    }

    VARIANT vDest{};
    VariantInit(&vDest);
    vDest.vt = VT_BSTR;
    vDest.bstrVal = SysAllocString(destDir.c_str());

    Folder* destFolder = nullptr;
    hr = shell->NameSpace(vDest, &destFolder);
    VariantClear(&vDest);
    if (FAILED(hr) || !destFolder) {
        zipFolder->Release();
        shell->Release();
        if (needUninit) CoUninitialize();
        return false;
    }

    FolderItems* items = nullptr;
    hr = zipFolder->Items(&items);
    if (FAILED(hr) || !items) {
        destFolder->Release();
        zipFolder->Release();
        shell->Release();
        if (needUninit) CoUninitialize();
        return false;
    }

    VARIANT varItems{};
    VariantInit(&varItems);
    varItems.vt = VT_DISPATCH;
    varItems.pdispVal = items;

    VARIANT opts{};
    VariantInit(&opts);
    opts.vt = VT_I4;
    opts.lVal = 0x0004 | 0x0200 | 0x0400 | 0x0100; // FOF_SILENT | NOCONFIRM | NOERRORUI | NOCONFIRMMKDIR

    VARIANT empty{};
    VariantInit(&empty);
    hr = destFolder->CopyHere(varItems, opts);
    VariantClear(&varItems);
    VariantClear(&opts);
    items->Release();
    destFolder->Release();
    zipFolder->Release();
    shell->Release();

    for (int i = 0; i < 240; ++i) {
        const auto probe = WinUtil::CombinePath(destDir, L"backup");
        if (WinUtil::DirectoryExists(probe)) break;
        Sleep(250);
    }

    if (needUninit) CoUninitialize();
    return SUCCEEDED(hr);
}