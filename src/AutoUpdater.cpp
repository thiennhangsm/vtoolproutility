#include "AutoUpdater.h"

#include "AppPaths.h"
#include "HttpClient.h"
#include "VToolServices.h"
#include "WinUtil.h"
#include "ZipUtil.h"
#include "autosign.hpp"
#include "util.hpp"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

namespace AutoUpdater {
namespace {

constexpr wchar_t kUpdateCheckBaseUrl[] =
    L"https://auto-dns-hacmac.jonson-server.workers.dev/v1/u?package=5&version=";
constexpr wchar_t kIpaSlotUrl[] =
    L"https://auto-dns-hacmac.jonson-server.workers.dev/v1/ipa?slot=pc";

std::wstring CurrentExePath() {
    wchar_t buf[MAX_PATH]{};
    const DWORD len = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return len > 0 ? std::wstring(buf, len) : L"";
}

std::wstring FindFirstExeInDir(const std::wstring& dir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    for (const auto& entry : fs::recursive_directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        auto ext = entry.path().extension().wstring();
        std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
        if (ext == L".exe") {
            return entry.path().wstring();
        }
    }
    return {};
}

std::string HeadRemoteIpaTag() {
    URL_COMPONENTS uc{sizeof(uc)};
    wchar_t host[256]{};
    wchar_t path[1024]{};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 1024;
    if (!WinHttpCrackUrl(kIpaSlotUrl, 0, 0, &uc)) return {};

    HINTERNET sess = WinHttpOpen(VToolApp::UserAgent, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                 WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!sess) return {};
    DWORD ms = 8000;
    WinHttpSetOption(sess, WINHTTP_OPTION_CONNECT_TIMEOUT, &ms, sizeof(ms));
    WinHttpSetOption(sess, WINHTTP_OPTION_RECEIVE_TIMEOUT, &ms, sizeof(ms));

    HINTERNET conn = WinHttpConnect(sess, host, uc.nPort, 0);
    if (!conn) {
        WinHttpCloseHandle(sess);
        return {};
    }
    const DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET req = WinHttpOpenRequest(conn, L"HEAD", path, nullptr, WINHTTP_NO_REFERER,
                                       WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    std::string tag;
    if (req) {
        if (WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(req, nullptr)) {
            DWORD status = 0, sz = sizeof(status);
            WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
            if (status >= 200 && status < 300) {
                wchar_t lenBuf[64]{};
                DWORD lenSz = sizeof(lenBuf);
                if (WinHttpQueryHeaders(req, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX,
                                        lenBuf, &lenSz, WINHTTP_NO_HEADER_INDEX)) {
                    tag = WinUtil::WideToUtf8(lenBuf);
                }
            }
        }
        WinHttpCloseHandle(req);
    }
    WinHttpCloseHandle(conn);
    WinHttpCloseHandle(sess);
    return tag;
}

} // namespace

ExeUpdateInfo CheckExeUpdate(const std::wstring& currentVersion) {
    ExeUpdateInfo info;
    HttpClient client(10);
    const std::wstring url = std::wstring(kUpdateCheckBaseUrl) + WinUtil::UrlEncodeFormValue(currentVersion);
    const auto resp = client.Get(url, VToolApp::UserAgent);
    if (!resp.ok || resp.statusCode < 200 || resp.statusCode >= 300) return info;

    const std::string utf8Body = WinUtil::WideToUtf8(WinUtil::Trim(resp.body));
    autosign::JsonVal root;
    if (autosign::ParseJson(utf8Body, root)) {
        if (root.get("ok").as_bool(false) && root.get("update_available").as_bool(false)) {
            info.latestVersion = WinUtil::Utf8ToWide(root.get("latest_version").as_str());
            info.downloadUrl = WinUtil::Utf8ToWide(root.get("download_url").as_str());
            info.expectedSha256 = WinUtil::Utf8ToWide(root.get("sha256").as_str());
            if (!info.latestVersion.empty()) {
                info.available = true;
            }
        }
        return info;
    }

    const std::wstring body = WinUtil::Trim(resp.body);
    if (body.rfind(L"UPDATE|", 0) == 0) {
        const size_t p1 = 7;
        const size_t p2 = body.find(L'|', p1);
        if (p2 != std::wstring::npos) {
            info.latestVersion = WinUtil::Trim(body.substr(p1, p2 - p1));
            info.downloadUrl = WinUtil::Trim(body.substr(p2 + 1));
            if (!info.latestVersion.empty() && !info.downloadUrl.empty()) {
                info.available = true;
            }
        }
    }
    return info;
}

bool DownloadAndApplyExeUpdate(const std::wstring& downloadUrl,
                               const std::wstring& expectedSha256,
                               const std::function<void(int pct, const std::wstring& status)>& onProgress) {
    const std::wstring curExe = CurrentExePath();
    if (curExe.empty() || downloadUrl.empty()) return false;

    if (onProgress) onProgress(10, L"Downloading update...");
    HttpClient client(180);
    std::vector<uint8_t> bytes;
    if (!client.DownloadToMemory(downloadUrl, bytes, VToolApp::UserAgent, [&](int pct) {
            if (onProgress) onProgress(10 + pct * 75 / 100, L"Downloading update...");
        })) {
        return false;
    }
    if (bytes.size() < 65536) return false;

    if (!expectedSha256.empty()) {
        const std::string actual = ng::sha256_hex(bytes.data(), bytes.size());
        if (!WinUtil::IEquals(WinUtil::Utf8ToWide(actual), WinUtil::Trim(expectedSha256))) {
            return false;
        }
    }

    wchar_t tmpBuf[MAX_PATH]{};
    GetTempPathW(MAX_PATH, tmpBuf);
    const std::wstring updDir = WinUtil::CombinePath(tmpBuf, L"VToolAutoUpdate");
    std::error_code ec;
    std::filesystem::remove_all(updDir, ec);
    std::filesystem::create_directories(updDir, ec);

    std::wstring stagedExe;
    if (ZipLooksUsableBytes(bytes)) {
        if (onProgress) onProgress(88, L"Extracting update...");
        const std::wstring unpackDir = WinUtil::CombinePath(updDir, L"unpacked");
        if (!ExtractZipFromMemory(bytes, unpackDir)) return false;
        stagedExe = FindFirstExeInDir(unpackDir);
    } else if (bytes[0] == 'M' && bytes[1] == 'Z') {
        stagedExe = WinUtil::CombinePath(updDir, L"VToolUpdate.exe");
        std::ofstream ofs(stagedExe, std::ios::binary);
        if (!ofs) return false;
        ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        ofs.close();
    }

    if (stagedExe.empty() || !WinUtil::FileExists(stagedExe)) return false;

    if (onProgress) onProgress(95, L"Applying update...");
    const DWORD pid = GetCurrentProcessId();
    const std::wstring batPath = WinUtil::CombinePath(updDir, L"apply_update.bat");
    {
        std::ofstream bat(batPath, std::ios::binary);
        if (!bat) return false;
        const std::string sCur = WinUtil::WideToUtf8(curExe);
        const std::string sNew = WinUtil::WideToUtf8(stagedExe);
        std::ostringstream ss;
        ss << "@echo off\r\n"
           << ":waitloop\r\n"
           << "tasklist /FI \"PID eq " << pid << "\" 2>NUL | find /I \"" << pid << "\" >NUL\r\n"
           << "if not errorlevel 1 (\r\n"
           << "  timeout /t 1 /nobreak >NUL\r\n"
           << "  goto waitloop\r\n"
           << ")\r\n"
           << "copy /y \"" << sNew << "\" \"" << sCur << "\" >NUL\r\n"
           << "if errorlevel 1 exit /b 1\r\n"
           << "start \"\" \"" << sCur << "\"\r\n"
           << "del \"%~f0\" >NUL 2>&1\r\n";
        bat << ss.str();
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"cmd.exe /c \"" + batPath + L"\"";
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(L'\0');
    if (!CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        return false;
    }
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return true;
}

bool SyncIpaCache(std::wstring& outCachePath, const std::function<void(const std::wstring& msg)>& onLog) {
    const std::wstring dataDir = AppPaths::LocalData();
    const std::wstring cacheIpa = WinUtil::CombinePath(dataDir, L"VToolProUsbExe.ipa");
    const std::wstring metaPath = WinUtil::CombinePath(dataDir, L"ipa_meta_v5.txt");
    outCachePath = cacheIpa;

    HttpClient client(15);
    const std::wstring metaUrl = std::wstring(kUpdateCheckBaseUrl) + L"0.0";
    const auto resp = client.Get(metaUrl, VToolApp::UserAgent);
    if (!resp.ok || resp.statusCode < 200 || resp.statusCode >= 300) {
        return WinUtil::FileExists(cacheIpa);
    }

    const std::string utf8Body = WinUtil::WideToUtf8(WinUtil::Trim(resp.body));
    autosign::JsonVal root;
    if (!autosign::ParseJson(utf8Body, root) || !root.get("ok").as_bool(false)) {
        return WinUtil::FileExists(cacheIpa);
    }

    const std::string dlUrlUtf8 = root.get("download_url").as_str();
    if (dlUrlUtf8.empty()) {
        return WinUtil::FileExists(cacheIpa);
    }
    std::string remoteTag = root.get("sha256").as_str();
    if (remoteTag.empty()) {
        remoteTag = std::to_string(root.get("file_size").as_int(0));
    }

    std::string localTag;
    if (WinUtil::FileExists(metaPath) && WinUtil::FileExists(cacheIpa)) {
        std::ifstream ifs(metaPath);
        std::getline(ifs, localTag);
    }

    if (!remoteTag.empty() && remoteTag == localTag && WinUtil::FileExists(cacheIpa)) {
        return true;
    }

    if (onLog) onLog(L"[UPD] Downloading latest VToolProUsbExe.ipa from server (package=5)...");
    HttpClient dlClient(120);
    std::vector<uint8_t> ipaBytes;
    if (!dlClient.DownloadToMemory(WinUtil::Utf8ToWide(dlUrlUtf8), ipaBytes, VToolApp::UserAgent)) {
        return WinUtil::FileExists(cacheIpa);
    }
    if (ipaBytes.size() < 100000 || !ZipLooksUsableBytes(ipaBytes)) {
        return WinUtil::FileExists(cacheIpa);
    }

    const std::wstring tmpIpa = cacheIpa + L".tmp";
    {
        std::ofstream ofs(tmpIpa, std::ios::binary);
        if (!ofs) return WinUtil::FileExists(cacheIpa);
        ofs.write(reinterpret_cast<const char*>(ipaBytes.data()), static_cast<std::streamsize>(ipaBytes.size()));
    }
    if (!MoveFileExW(tmpIpa.c_str(), cacheIpa.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmpIpa.c_str());
        return WinUtil::FileExists(cacheIpa);
    }
    {
        std::ofstream mfs(metaPath, std::ios::trunc);
        if (mfs) mfs << remoteTag;
    }
    if (onLog) onLog(L"[UPD] Companion IPA updated (" + std::to_wstring(ipaBytes.size()) + L" bytes).");
    return true;
}

} // namespace AutoUpdater
