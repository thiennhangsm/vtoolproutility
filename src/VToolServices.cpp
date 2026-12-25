#include "VToolServices.h"

#include "HttpClient.h"
#include "WinUtil.h"

#include <algorithm>
#include <cctype>
#include <regex>
#include <thread>

namespace SerialAuth {

namespace {

std::wstring LowerAscii(std::wstring s) {
    for (auto& ch : s) ch = static_cast<wchar_t>(::towlower(ch));
    return s;
}

bool ContainsAny(const std::wstring& haystack, std::initializer_list<const wchar_t*> needles) {
    for (const wchar_t* n : needles) {
        if (haystack.find(n) != std::wstring::npos) return true;
    }
    return false;
}

} // namespace

SerialCheckOutcome Check(const std::wstring& serial) {
    const auto trimmed = WinUtil::Trim(serial);
    if (trimmed.empty() || trimmed == L"-") return SerialCheckOutcome::NotRegistered;

    std::wstring url = CheckUrl;
    url += WinUtil::UrlEncodeFormValue(WinUtil::ToUpper(trimmed));
    HttpClient client(12);
    const auto resp = client.Get(url, VToolApp::UserAgent);

    const auto lowBody = LowerAscii(WinUtil::Trim(resp.body));
    if (resp.statusCode == 401 || resp.statusCode == 403) {
        if (!ContainsAny(lowBody, {L"<html", L"cloudflare", L"just a moment"})) {
            return SerialCheckOutcome::AuthFailed;
        }
        return SerialCheckOutcome::NetworkError;
    }
    if (resp.statusCode == 200 && !lowBody.empty()) {
        return IsAuthorized(resp.body) ? SerialCheckOutcome::Authorized : SerialCheckOutcome::NotRegistered;
    }
    if (resp.ok) {
        return IsAuthorized(resp.body) ? SerialCheckOutcome::Authorized : SerialCheckOutcome::NotRegistered;
    }
    return SerialCheckOutcome::NetworkError;
}

bool IsAuthorized(const std::wstring& body) {
    const auto trimmed = WinUtil::Trim(body);
    if (trimmed.empty()) return false;
    const auto low = LowerAscii(trimmed);

    if (low.find(L"<html") != std::wstring::npos) return false;

    // JSON response from Cloudflare Worker (/v1/c?service=697&serial=...)
    if (trimmed.front() == L'{') {
        static const std::wregex expiredRx(L"\"expired\"\\s*:\\s*true", std::regex_constants::icase);
        static const std::wregex blockedRx(L"\"blocked\"\\s*:\\s*true", std::regex_constants::icase);
        if (std::regex_search(trimmed, expiredRx) || std::regex_search(trimmed, blockedRx)) return false;

        static const std::wregex regBoolRx(L"\"(?:registered|authorized)\"\\s*:\\s*(true|false|1|0)",
                                           std::regex_constants::icase);
        std::wsmatch m;
        if (std::regex_search(trimmed, m, regBoolRx) && m.size() > 1) {
            const auto v = LowerAscii(m[1].str());
            return v == L"true" || v == L"1";
        }

        static const std::wregex regStrRx(L"\"(?:registered|authorized)\"\\s*:\\s*\"([^\"]+)\"",
                                          std::regex_constants::icase);
        if (std::regex_search(trimmed, m, regStrRx) && m.size() > 1) {
            const auto v = LowerAscii(WinUtil::Trim(m[1].str()));
            if (v == L"1" || v == L"true" || v == L"yes" || v == L"ok" || v == L"authorized" || v == L"registered")
                return true;
            return false;
        }

        static const std::wregex statusRx(L"\"status\"\\s*:\\s*\"([^\"]+)\"", std::regex_constants::icase);
        if (std::regex_search(trimmed, m, statusRx) && m.size() > 1) {
            const auto v = LowerAscii(WinUtil::Trim(m[1].str()));
            return v == L"ok" || v == L"registered" || v == L"authorized" || v == L"valid" || v == L"active";
        }

        static const std::wregex okRx(L"\"ok\"\\s*:\\s*(true|false|1|0)", std::regex_constants::icase);
        if (std::regex_search(trimmed, m, okRx) && m.size() > 1) {
            const auto v = LowerAscii(m[1].str());
            return v == L"true" || v == L"1";
        }
        return false;
    }

    if (ContainsAny(low, {L"not_authorized", L"not authorized", L"not_registered", L"not registered", L"unregistered",
                          L"unauthorized", L"invalid", L"error", L"denied", L"blocked", L"expired"}) ||
        low == L"false" || low == L"no" || low == L"0" || low == L"null") {
        return false;
    }

    return low == L"ok" || low == L"registered" || low == L"already registered" || low == L"authorized" ||
           low == L"valid" || low == L"active" || low == L"true" || low == L"1" ||
           low.find(L"authorized") != std::wstring::npos;
}

} // namespace SerialAuth

namespace TelegramNotify {
namespace {

void SendViaGateway(std::wstring body) {
    HttpClient client(15);
    (void)client.PostForm(NotifyUrl, body, VToolApp::UserAgent);
}

} // namespace

void NotifyMdmSuccess(const DeviceSnapshot& snap) {
    const std::wstring device =
        snap.productType.size() >= 4 && _wcsnicmp(snap.productType.c_str(), L"iPad", 4) == 0 ? L"iPad" : L"iPhone";
    const std::wstring model = snap.friendlyModelName.empty() ? snap.productType : snap.friendlyModelName;

    std::wstring body = L"product_name=";
    body += WinUtil::UrlEncodeFormValue(VToolApp::ProductName);
    body += L"&platform=";
    body += WinUtil::UrlEncodeFormValue(VToolApp::TelegramPlatform);
    body += L"&device=";
    body += WinUtil::UrlEncodeFormValue(device);
    body += L"&model=";
    body += WinUtil::UrlEncodeFormValue(model);
    body += L"&ios=";
    body += WinUtil::UrlEncodeFormValue(snap.productVersion);
    body += L"&serial=";
    body += WinUtil::UrlEncodeFormValue(WinUtil::Trim(snap.serialNumber));
    body += L"&udid=";
    body += WinUtil::UrlEncodeFormValue(snap.udid);

    std::thread(SendViaGateway, std::move(body)).detach();
}

} // namespace TelegramNotify
