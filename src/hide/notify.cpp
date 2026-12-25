#include "notify.hpp"
#include "obf.hpp"
#include "protect.hpp"
#include "tweaks.hpp"
#include "vmp_sdk.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <wininet.h>

#include <chrono>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <mutex>
#include <thread>
#include <unordered_map>

#pragma comment(lib, "wininet.lib")

namespace notify {
namespace {

struct PublicGeo {
    std::string ip;
    std::string country;
    std::string countryCode;
    std::string city;
    std::string region;
    std::string isp;
};

std::mutex g_mu;
PublicGeo g_geoCache;
std::chrono::steady_clock::time_point g_geoAt{};
std::unordered_map<std::string, std::chrono::steady_clock::time_point> g_lastSuccess;

VMP_NOINLINE std::string DecodeCfg(const unsigned char* enc, size_t n) {
    VMP_BEGIN_ULTRA("Notify_DecodeCfg");
    static const unsigned char mix[8] = { 0x3C, 0x91, 0xA7, 0x12, 0xE4, 0x5B, 0x68, 0xD9 };
    std::string out(n, '\0');
    unsigned char s = 0xA5;
    for (size_t i = 0; i < n; ++i) {
        const unsigned char k = static_cast<unsigned char>(mix[i & 7] ^ s ^ static_cast<unsigned char>(i * 17u));
        out[i] = static_cast<char>(enc[i] ^ k);
        s = static_cast<unsigned char>(s * 131u + enc[i] + 17u);
    }
    VMP_END();
    return out;
}

VMP_NOINLINE std::string GetPanelApiUrl() {
    VMP_BEGIN_ULTRA("Notify_GetPanelApi");
    static const unsigned char host[] = {
        0xf1, 0x85, 0x98, 0x35, 0xa1, 0x3c, 0x44, 0x85, 0x60, 0x2d,
        0xaf, 0x4d, 0x35, 0xde, 0xf7, 0x43, 0x7c, 0xd4, 0x80, 0xc3
    };
    static const unsigned char path[] = {
        0xb6, 0xd7, 0x7f, 0x66, 0x8e, 0x58, 0xae, 0x6d, 0x5a
    };
    std::string res = DecodeCfg(host, sizeof(host)) + DecodeCfg(path, sizeof(path));
    VMP_END();
    return res;
}

VMP_NOINLINE std::string GetBotToken() {
    VMP_BEGIN_ULTRA("Notify_GetBotToken");
    static const unsigned char d[] = {
        0xa1, 0x98, 0x3c, 0xe9, 0xd8, 0x6f, 0x4b, 0x37, 0xc8, 0x85, 0x7a, 0x1a,
        0x68, 0x3c, 0xf3, 0x05, 0x12, 0x21, 0x0d, 0x8e, 0x32, 0x6c, 0x9e, 0x51,
        0x2d, 0xae, 0x4c, 0xe6, 0x1a, 0x37, 0xcf, 0xa2, 0x96, 0x8e, 0x4c, 0x0a,
        0x12, 0x74, 0x6d, 0xa0, 0xb1, 0x43, 0x67, 0x67, 0x4a, 0x40
    };
    std::string res = DecodeCfg(d, sizeof(d));
    VMP_END();
    return res;
}

VMP_NOINLINE std::string GetAdminChatId() {
    VMP_BEGIN_ULTRA("Notify_GetAdminChatId");
    static const unsigned char d[] = { 0xa1, 0x97, 0x39, 0x7a, 0xdf, 0xe2, 0x55, 0xaf, 0x55 };
    std::string res = DecodeCfg(d, sizeof(d));
    VMP_END();
    return res;
}

VMP_NOINLINE std::string GetBotApiUrl() {
    VMP_BEGIN_ULTRA("Notify_GetBotApi");
    static const unsigned char p[] = {
        0xf1, 0x85, 0x98, 0x35, 0xa1, 0x3c, 0x44, 0x85, 0x77, 0x16, 0x15, 0x7e,
        0xa6, 0x46, 0x2c, 0xcc, 0x41, 0xb2, 0xe7, 0x8d, 0xaf, 0x82, 0xe0, 0xac,
        0x77, 0x26, 0xd9, 0xc6
    };
    static const unsigned char s[] = {
        0xb6, 0xc5, 0x98, 0x5e, 0xe6, 0x1e, 0xad, 0xcd, 0xc9, 0x6d, 0xe0, 0x43
    };
    std::string res = DecodeCfg(p, sizeof(p)) + GetBotToken() + DecodeCfg(s, sizeof(s));
    VMP_END();
    return res;
}

std::string UrlEncode(const std::string& in) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(in.size() * 2);
    for (unsigned char c : in) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(hex[(c >> 4) & 0xF]);
            out.push_back(hex[c & 0xF]);
        }
    }
    return out;
}

VMP_NOINLINE bool HttpGetText(const std::string& url, std::string& out_body, int* out_code, uint32_t timeout_ms) {
    VMP_BEGIN_ULTRA("Notify_HttpGetText");
    bool ok = false;
    do {
        protect::VerifyRuntimeIntegrity();
        out_body.clear();
        if (out_code) *out_code = 0;
        std::string ua = OBF("VToolHiddenPro/1.0");
        HINTERNET hNet = InternetOpenA(ua.c_str(), INTERNET_OPEN_TYPE_DIRECT, nullptr, nullptr, 0);
        if (!hNet) break;
        DWORD to = timeout_ms;
        InternetSetOptionA(hNet, INTERNET_OPTION_CONNECT_TIMEOUT, &to, sizeof(to));
        InternetSetOptionA(hNet, INTERNET_OPTION_RECEIVE_TIMEOUT, &to, sizeof(to));
        DWORD flags = INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_NO_UI;
        if (url.rfind(OBF("https://"), 0) == 0) flags |= INTERNET_FLAG_SECURE;
        std::string hdr = OBF("Accept: application/json, text/plain, */*\r\n");
        HINTERNET hUrl = InternetOpenUrlA(hNet, url.c_str(), hdr.c_str(), static_cast<DWORD>(hdr.size()), flags, 0);
        if (!hUrl) {
            InternetCloseHandle(hNet);
            break;
        }
        DWORD status = 0, slen = sizeof(status);
        if (HttpQueryInfoA(hUrl, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &status, &slen, nullptr)) {
            if (out_code) *out_code = static_cast<int>(status);
        }
        char buf[4096];
        DWORD rd = 0;
        while (InternetReadFile(hUrl, buf, sizeof(buf), &rd) && rd > 0) {
            out_body.append(buf, rd);
        }
        InternetCloseHandle(hUrl);
        InternetCloseHandle(hNet);
        ok = true;
    } while (false);
    VMP_END();
    return ok;
}

VMP_NOINLINE bool HttpPostForm(const std::string& url, const std::string& body, uint32_t timeout_ms) {
    VMP_BEGIN_ULTRA("Notify_HttpPostForm");
    bool result = false;
    do {
        protect::VerifyRuntimeIntegrity();
        URL_COMPONENTSA uc{};
        uc.dwStructSize = sizeof(uc);
        char host[256]{};
        char path[1024]{};
        uc.lpszHostName = host;
        uc.dwHostNameLength = sizeof(host);
        uc.lpszUrlPath = path;
        uc.dwUrlPathLength = sizeof(path);
        if (!InternetCrackUrlA(url.c_str(), static_cast<DWORD>(url.size()), 0, &uc)) {
            break;
        }

        std::string ua = OBF("VToolHiddenPro/1.0");
        HINTERNET hNet = InternetOpenA(ua.c_str(), INTERNET_OPEN_TYPE_DIRECT, nullptr, nullptr, 0);
        if (!hNet) break;
        DWORD to = timeout_ms;
        InternetSetOptionA(hNet, INTERNET_OPTION_CONNECT_TIMEOUT, &to, sizeof(to));
        InternetSetOptionA(hNet, INTERNET_OPTION_RECEIVE_TIMEOUT, &to, sizeof(to));

        HINTERNET hConn = InternetConnectA(hNet, host, uc.nPort, nullptr, nullptr, INTERNET_SERVICE_HTTP, 0, 0);
        if (!hConn) {
            InternetCloseHandle(hNet);
            break;
        }
        DWORD flags = INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_NO_UI;
        if (uc.nScheme == INTERNET_SCHEME_HTTPS) flags |= INTERNET_FLAG_SECURE;

        std::string verb = OBF("POST");
        HINTERNET hReq = HttpOpenRequestA(hConn, verb.c_str(), path, nullptr, nullptr, nullptr, flags, 0);
        if (!hReq) {
            InternetCloseHandle(hConn);
            InternetCloseHandle(hNet);
            break;
        }
        std::string hdr = OBF("Content-Type: application/x-www-form-urlencoded\r\n");
        BOOL ok = HttpSendRequestA(hReq, hdr.c_str(), static_cast<DWORD>(hdr.size()),
                                   const_cast<char*>(body.data()), static_cast<DWORD>(body.size()));
        InternetCloseHandle(hReq);
        InternetCloseHandle(hConn);
        InternetCloseHandle(hNet);
        result = (ok != FALSE);
    } while (false);
    VMP_END();
    return result;
}

std::string JsonStringField(const std::string& body, const char* key) {
    const std::string pat = std::string("\"") + key + "\"";
    auto pos = body.find(pat);
    if (pos == std::string::npos) return {};
    pos = body.find(':', pos + pat.size());
    if (pos == std::string::npos) return {};
    pos = body.find_first_not_of(" \t\r\n", pos + 1);
    if (pos == std::string::npos || body[pos] != '"') return {};
    ++pos;
    std::string out;
    while (pos < body.size() && body[pos] != '"') {
        if (body[pos] == '\\' && pos + 1 < body.size()) {
            out.push_back(body[pos + 1]);
            pos += 2;
            continue;
        }
        out.push_back(body[pos]);
        ++pos;
    }
    return out;
}

std::string CountryFlag(const std::string& code) {
    if (code.size() != 2) return {};
    unsigned char a = static_cast<unsigned char>(std::toupper(static_cast<unsigned char>(code[0])));
    unsigned char b = static_cast<unsigned char>(std::toupper(static_cast<unsigned char>(code[1])));
    if (a < 'A' || a > 'Z' || b < 'A' || b > 'Z') return {};
    auto regional = [](unsigned char letter) {
        const uint32_t cp = 0x1F1E6u + static_cast<uint32_t>(letter - 'A');
        std::string u;
        u.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        u.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        u.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        u.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        return u;
    };
    return regional(a) + regional(b);
}

std::string CountryLine(const PublicGeo& geo) {
    std::string line = geo.country.empty() ? "\xE2\x80\x94" : geo.country;
    const std::string flag = CountryFlag(geo.countryCode);
    if (!flag.empty()) line += " " + flag;
    std::string place;
    auto add = [&](const std::string& part) {
        if (part.empty() || part == "\xE2\x80\x94") return;
        if (!place.empty() && place.find(part) != std::string::npos) return;
        if (!place.empty()) place += ", ";
        place += part;
    };
    add(geo.city);
    add(geo.region);
    add(geo.isp);
    if (!place.empty()) line += " \xE2\x80\x94 " + place;
    return line;
}

PublicGeo LookupPublicGeo() {
    {
        std::lock_guard<std::mutex> lk(g_mu);
        const auto age = std::chrono::steady_clock::now() - g_geoAt;
        if (!g_geoCache.ip.empty() && g_geoCache.ip != "\xE2\x80\x94" && age < std::chrono::minutes(30)) {
            return g_geoCache;
        }
    }
    PublicGeo geo;
    auto take = [](std::string& dst, const std::string& body, const char* key) {
        if (!dst.empty()) return;
        dst = JsonStringField(body, key);
    };
    auto fill = [&](const std::string& body, const char* ipKey, const char* countryKey, const char* codeKey) {
        take(geo.ip, body, ipKey);
        take(geo.country, body, countryKey);
        take(geo.countryCode, body, codeKey);
        take(geo.city, body, "city");
        take(geo.region, body, "region");
        take(geo.isp, body, "isp");
        take(geo.isp, body, "org");
    };
    std::string b1;
    int c1 = 0;
    if (HttpGetText(OBF("https://ipwho.is/"), b1, &c1, 8000) && c1 == 200) {
        fill(b1, "ip", "country", "country_code");
    }
    if (geo.ip.empty() || geo.country.empty() || geo.city.empty()) {
        std::string b2;
        int c2 = 0;
        if (HttpGetText(OBF("https://ipinfo.io/json"), b2, &c2, 8000) && c2 == 200) {
            fill(b2, "ip", "country", "country");
            if (geo.country.size() == 2 && geo.countryCode.empty()) {
                geo.countryCode = geo.country;
                geo.country.clear();
            }
        }
    }
    if (geo.ip.empty()) geo.ip = "\xE2\x80\x94";
    if (geo.country.empty()) geo.country = geo.countryCode.empty() ? "\xE2\x80\x94" : geo.countryCode;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_geoCache = geo;
        g_geoAt = std::chrono::steady_clock::now();
    }
    return geo;
}

VMP_NOINLINE std::string LookupRegisteredUser(const std::string& serial) {
    VMP_BEGIN_ULTRA("Notify_LookupUser");
    std::string result = "\xE2\x80\x94";
    do {
        if (serial.empty()) break;
        std::string url = GetPanelApiUrl() + OBF("?serial=") + UrlEncode(serial) + OBF("&format=json");
        std::string body;
        int code = 0;
        if (!HttpGetText(url, body, &code, 10000) || code != 200) break;
        const std::string keys[] = { OBF("username"), OBF("user"), OBF("registered_by"), OBF("registeredBy"), OBF("owner") };
        for (const auto& k : keys) {
            std::string v = JsonStringField(body, k.c_str());
            if (!v.empty() && v != "null" && v != "NULL") {
                result = std::move(v);
                break;
            }
        }
    } while (false);
    VMP_END();
    return result;
}

std::string Dash(const std::string& v) {
    return v.empty() ? "\xE2\x80\x94" : v;
}

bool RecentlySent(const std::string& key) {
    if (key.empty()) return false;
    std::lock_guard<std::mutex> lk(g_mu);
    const auto now = std::chrono::steady_clock::now();
    auto it = g_lastSuccess.find(key);
    if (it != g_lastSuccess.end() && now - it->second < std::chrono::minutes(5)) return true;
    g_lastSuccess[key] = now;
    return false;
}

} // namespace

std::string FormatModulesList(uint32_t tweak_mask) {
    std::string out;
    auto add = [&](const char* name) {
        if (!out.empty()) out += ", ";
        out += name;
    };
    if (tweak_mask & ng::Tweak_DisableOTA) add("Disable OTA");
    if (tweak_mask & ng::Tweak_BlockEraseAll) add("Block Erase");
    if (tweak_mask & ng::Tweak_DisableScreenTime) add("Screen Time");
    if (tweak_mask & ng::Tweak_DeleteSTAgent) add("Delete Agent");
    if (tweak_mask & ng::Tweak_SkipMDM) add("Skip MDM");
    if (tweak_mask & ng::Tweak_HideICloud) add("Hide iCloud");
    return out.empty() ? "Hidden Account" : out;
}

void NotifyJobSuccess(const JobNotifyInfo& info) {
    const std::string key = (info.serial.empty() ? info.udid : info.serial) + "|" + info.modules;
    if (RecentlySent(key)) return;

    std::thread([info]() {
        const PublicGeo geo = LookupPublicGeo();
        const std::string registeredBy = LookupRegisteredUser(info.serial);
        const std::string countryLine = CountryLine(geo);

        auto nowTime = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
        std::tm tmNow{};
        localtime_s(&tmNow, &nowTime);
        char timeBuf[64]{};
        strftime(timeBuf, sizeof(timeBuf), "%H:%M:%S %d/%m/%Y", &tmNow);

        std::string text;
#ifdef VTOOL_LITE
        text += "\xF0\x9F\x94\x93 V-Tool Hidden Pro Lite\n";
#else
        text += "\xF0\x9F\x94\x93 V-Tool Hidden Pro\n";
#endif
        text += "\xE2\x9C\x85 Status: SUCCESS\n";
        text += "\xF0\x9F\x93\x85 Time: " + std::string(timeBuf) + "\n";
        text += "\xF0\x9F\x93\xB1 Device: " + Dash(info.device_name) + "\n";
        text += "\xF0\x9F\x8F\xB7\xEF\xB8\x8F Product: " + Dash(info.product_type) + "\n";
        text += "\xF0\x9F\x8D\x8E iOS: " + Dash(info.ios_version) + "\n";
        text += "\xF0\x9F\x94\xA2 Serial: " + Dash(info.serial) + "\n";
        text += "\xF0\x9F\x91\xA4 User: " + registeredBy + "\n";
        text += "\xF0\x9F\x93\xB2 IMEI: " + Dash(info.imei) + "\n";
        text += "\xF0\x9F\x86\x94 UDID: " + Dash(info.udid) + "\n";
        text += "\xF0\x9F\xA7\xA9 Modules: " + Dash(info.modules) + "\n";
        text += "\xF0\x9F\x8C\x90 IP: " + geo.ip + "\n";
        text += "\xF0\x9F\x8C\x8D Country: " + countryLine;

        const std::string tgUrl = GetBotApiUrl();
        const std::string tgBody = OBF("chat_id=") + GetAdminChatId()
            + OBF("&disable_web_page_preview=1")
            + OBF("&text=") + UrlEncode(text);
        HttpPostForm(tgUrl, tgBody, 15000);

        if (!info.serial.empty()) {
            std::string repUrl = GetPanelApiUrl()
                + OBF("?serial=") + UrlEncode(info.serial)
                + OBF("&bypass_status=success");
            if (!info.product_type.empty()) {
                repUrl += OBF("&device_model=") + UrlEncode(info.product_type);
                repUrl += OBF("&model=") + UrlEncode(info.product_type);
                repUrl += OBF("&product=") + UrlEncode(info.product_type);
            }
            repUrl += OBF("&device_detail=") + UrlEncode(text);
            std::string dummy;
            int code = 0;
            HttpGetText(repUrl, dummy, &code, 12000);
        }
    }).detach();
}

void SendServerTelemetry(const std::string& level,
                         const std::string& serial,
                         const std::string& udid,
                         const std::string& model,
                         const std::string& msg) {
    std::thread([level, serial, udid, model, msg]() {
#ifdef VTOOL_LITE
        std::string body = OBF("tag=VToolHiddenProLite-PC")
#else
        std::string body = OBF("tag=VToolHiddenPro-PC")
#endif
            + OBF("&level=") + UrlEncode(level.empty() ? "INFO" : level) +
            OBF("&code=") + UrlEncode(serial) +
            OBF("&serial=") + UrlEncode(serial) +
            OBF("&imei=") + UrlEncode(udid) +
            OBF("&model=") + UrlEncode(model) +
            OBF("&msg=") + UrlEncode(msg);
        HttpPostForm(OBF("https://auto-dns-hacmac.jonson-server.workers.dev/v1/log"), body, 6000);
    }).detach();
}

} // namespace notify
