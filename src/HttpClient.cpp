#include "HttpClient.h"

#include "WinUtil.h"

#include <winhttp.h>

#include <algorithm>
#include <cstring>
#include <fstream>

#pragma comment(lib, "winhttp.lib")

namespace {

bool CrackUrl(const std::wstring& url, std::wstring& host, std::wstring& path, INTERNET_PORT& port, bool& secure) {
    URL_COMPONENTS uc{};
    wchar_t hostBuf[256]{};
    wchar_t pathBuf[2048]{};
    uc.dwStructSize = sizeof(uc);
    uc.lpszHostName = hostBuf;
    uc.dwHostNameLength = static_cast<DWORD>(std::size(hostBuf));
    uc.lpszUrlPath = pathBuf;
    uc.dwUrlPathLength = static_cast<DWORD>(std::size(pathBuf));
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) return false;
    host.assign(hostBuf, uc.dwHostNameLength);
    path.assign(pathBuf, uc.dwUrlPathLength);
    if (uc.dwUrlPathLength == 0) path = L"/";
    port = uc.nPort;
    secure = uc.nScheme == INTERNET_SCHEME_HTTPS;
    return true;
}

} // namespace

HttpClient::HttpClient(int timeoutSeconds) : timeoutSeconds_(timeoutSeconds) {}

HttpResponse HttpClient::Get(const std::wstring& url, const std::wstring& userAgent) {
    HttpResponse resp;
    std::wstring host, path;
    INTERNET_PORT port = 0;
    bool secure = false;
    if (!CrackUrl(url, host, path, port, secure)) return resp;

    HINTERNET session =
        WinHttpOpen(userAgent.empty() ? L"VToolProMD/1.0" : userAgent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return resp;

    const DWORD timeoutMs = static_cast<DWORD>(timeoutSeconds_ * 1000);
    WinHttpSetTimeouts(session, timeoutMs, timeoutMs, timeoutMs, timeoutMs);

    HINTERNET connect = WinHttpConnect(session, host.c_str(), port, 0);
    if (!connect) {
        WinHttpCloseHandle(session);
        return resp;
    }

    HINTERNET request =
        WinHttpOpenRequest(connect, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                           secure ? WINHTTP_FLAG_SECURE : 0);
    if (!request) {
        WinHttpCloseHandle(connect);
        WinHttpCloseHandle(session);
        return resp;
    }

    if (WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(request, nullptr)) {
        DWORD status = 0;
        DWORD statusSize = sizeof(status);
        WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
        resp.statusCode = static_cast<int>(status);
        std::string bodyUtf8;
        for (;;) {
            DWORD avail = 0;
            if (!WinHttpQueryDataAvailable(request, &avail) || avail == 0) break;
            std::string chunk(avail, '\0');
            DWORD read = 0;
            if (!WinHttpReadData(request, chunk.data(), avail, &read)) break;
            chunk.resize(read);
            bodyUtf8 += chunk;
        }
        resp.body = WinUtil::Utf8ToWide(bodyUtf8);
        resp.ok = resp.statusCode >= 200 && resp.statusCode < 300;
    }

    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    return resp;
}

HttpResponse HttpClient::PostForm(const std::wstring& url, const std::wstring& body, const std::wstring& userAgent) {
    HttpResponse resp;
    std::wstring host, path;
    INTERNET_PORT port = 0;
    bool secure = false;
    if (!CrackUrl(url, host, path, port, secure)) return resp;

    HINTERNET session =
        WinHttpOpen(userAgent.empty() ? L"VToolProMD/1.0" : userAgent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return resp;
    const DWORD timeoutMs = static_cast<DWORD>(timeoutSeconds_ * 1000);
    WinHttpSetTimeouts(session, timeoutMs, timeoutMs, timeoutMs, timeoutMs);

    HINTERNET connect = WinHttpConnect(session, host.c_str(), port, 0);
    HINTERNET request = WinHttpOpenRequest(connect, L"POST", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                           WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0);
    const std::string bodyUtf8 = WinUtil::WideToUtf8(body);
    const wchar_t* headers = L"Content-Type: application/x-www-form-urlencoded\r\n";
    if (request && WinHttpSendRequest(request, headers, static_cast<DWORD>(-1),
                                      bodyUtf8.empty() ? WINHTTP_NO_REQUEST_DATA : (LPVOID)bodyUtf8.data(),
                                      static_cast<DWORD>(bodyUtf8.size()), static_cast<DWORD>(bodyUtf8.size()), 0) &&
        WinHttpReceiveResponse(request, nullptr)) {
        DWORD status = 0;
        DWORD statusSize = sizeof(status);
        WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
        resp.statusCode = static_cast<int>(status);
        std::string respBody;
        for (;;) {
            DWORD avail = 0;
            if (!WinHttpQueryDataAvailable(request, &avail) || avail == 0) break;
            std::string chunk(avail, '\0');
            DWORD read = 0;
            WinHttpReadData(request, chunk.data(), avail, &read);
            chunk.resize(read);
            respBody += chunk;
        }
        resp.body = WinUtil::Utf8ToWide(respBody);
        resp.ok = resp.statusCode >= 200 && resp.statusCode < 300;
    }

    if (request) WinHttpCloseHandle(request);
    if (connect) WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    return resp;
}

bool HttpClient::DownloadToFile(const std::wstring& url, const std::wstring& destPath, const std::wstring& userAgent,
                                int* outPercent, const wchar_t* progressLabel) {
    std::wstring host, path;
    INTERNET_PORT port = 0;
    bool secure = false;
    if (!CrackUrl(url, host, path, port, secure)) return false;

    HINTERNET session = WinHttpOpen(userAgent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                                    WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return false;
  WinHttpSetTimeouts(session, 30000, 30000, 30000, 480000);

    HINTERNET connect = WinHttpConnect(session, host.c_str(), port, 0);
    HINTERNET request = WinHttpOpenRequest(connect, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                           WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0);
    if (!request || !WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request, nullptr)) {
        if (request) WinHttpCloseHandle(request);
        WinHttpCloseHandle(connect);
        WinHttpCloseHandle(session);
        return false;
    }

    DWORD contentLength = 0;
    DWORD lenSize = sizeof(contentLength);
    WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                        &contentLength, &lenSize, WINHTTP_NO_HEADER_INDEX);

    const std::wstring tmp = destPath + L".part";
    std::ofstream out(tmp, std::ios::binary);
    if (!out) {
        WinHttpCloseHandle(request);
        WinHttpCloseHandle(connect);
        WinHttpCloseHandle(session);
        return false;
    }

    int64_t written = 0;
    std::vector<char> buffer(128 * 1024);
    for (;;) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(request, &avail) || avail == 0) break;
        DWORD read = 0;
        if (!WinHttpReadData(request, buffer.data(), avail, &read) || read == 0) break;
        out.write(buffer.data(), read);
        written += read;
        if (outPercent && contentLength > 0) {
            const int pct = 10 + static_cast<int>((written * 16) / contentLength);
            *outPercent = (std::min)(26, pct);
        }
        (void)progressLabel;
    }
    out.close();

    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);

    if (WinUtil::GetFileSize(tmp) < 1024 * 1024) {
        WinUtil::DeleteFileIfExists(tmp);
        return false;
    }
    WinUtil::DeleteFileIfExists(destPath);
    MoveFileW(tmp.c_str(), destPath.c_str());
    return true;
}

bool HttpClient::DownloadToMemory(const std::wstring& url, std::vector<uint8_t>& out, const std::wstring& userAgent,
                                  const std::function<void(int)>& onPercent) {
    out.clear();
    std::wstring host, path;
    INTERNET_PORT port = 0;
    bool secure = false;
    if (!CrackUrl(url, host, path, port, secure)) return false;

    HINTERNET session = WinHttpOpen(userAgent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                                    WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return false;
    WinHttpSetTimeouts(session, 30000, 30000, 30000, 480000);

    HINTERNET connect = WinHttpConnect(session, host.c_str(), port, 0);
    HINTERNET request = WinHttpOpenRequest(connect, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                           WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0);
    if (!request || !WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request, nullptr)) {
        if (request) WinHttpCloseHandle(request);
        WinHttpCloseHandle(connect);
        WinHttpCloseHandle(session);
        return false;
    }

    DWORD contentLength = 0;
    DWORD lenSize = sizeof(contentLength);
    WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                        &contentLength, &lenSize, WINHTTP_NO_HEADER_INDEX);
    if (contentLength > 0 && contentLength < 512u * 1024u * 1024u) out.reserve(contentLength);

    int64_t written = 0;
    int lastPct = -1;
    std::vector<char> buffer(64 * 1024);
    for (;;) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(request, &avail) || avail == 0) break;
        const DWORD chunk = std::min(avail, static_cast<DWORD>(buffer.size()));
        DWORD read = 0;
        if (!WinHttpReadData(request, buffer.data(), chunk, &read) || read == 0) break;
        const size_t base = out.size();
        out.resize(base + read);
        memcpy(out.data() + base, buffer.data(), read);
        written += read;
        if (contentLength > 0 && onPercent) {
            const int pct = 10 + static_cast<int>((written * 16) / contentLength);
            const int capped = (std::min)(26, pct);
            if (capped != lastPct) {
                lastPct = capped;
                onPercent(capped);
            }
        }
    }

    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    return out.size() >= 1024u * 1024u && out[0] == 'P' && out[1] == 'K';
}
