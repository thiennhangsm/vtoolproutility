#include "autosign.hpp"
#include "AutoUpdater.h"
#include "airtraffic.hpp"
#include "app.hpp"
#include "device.hpp"
#include "notify.hpp"
#include "obf.hpp"
#include "plist_mini.hpp"
#include "protect.hpp"
#include "util.hpp"
#include "vmp_sdk.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <wininet.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#pragma comment(lib, "wininet.lib")

namespace autosign {

VMP_NOINLINE static std::string GetSerialEndpoint() {
    VMP_BEGIN_ULTRA("AutoSign_SerialUrl");
    std::string r = OBF("https://auto-dns-hacmac.jonson-server.workers.dev/v1/usb/c?sn=");
    VMP_END();
    return r;
}
VMP_NOINLINE static std::string GetGatewayEndpoint() {
    VMP_BEGIN_ULTRA("AutoSign_GatewayUrl");
    std::string r = OBF("https://auto-dns-hacmac.jonson-server.workers.dev/v1/cert");
    VMP_END();
    return r;
}
VMP_NOINLINE static std::string GetIpaDownloadUrl() {
    VMP_BEGIN_ULTRA("AutoSign_IpaUrl");
    std::string r = OBF("https://auto-dns-hacmac.jonson-server.workers.dev/v1/ipa?slot=pc");
    VMP_END();
    return r;
}
VMP_NOINLINE static std::string GetZsignUrl() {
    VMP_BEGIN_ULTRA("AutoSign_ZsignUrl");
    std::string r = OBF("https://github.com/zhlynn/zsign/releases/latest/download/zsign-windows-x64.zip");
    VMP_END();
    return r;
}
VMP_NOINLINE static std::string GetCertIpaEndpoint() {
    VMP_BEGIN_ULTRA("AutoSign_CertIpaUrl");
    std::string r = OBF("https://auto-dns-hacmac.jonson-server.workers.dev/v1/cert");
    VMP_END();
    return r;
}

const JsonVal& JsonVal::get(const std::string& k) const {
    static const JsonVal kEmpty;
    if (type != Object) return kEmpty;
    auto it = obj.find(k);
    return it == obj.end() ? kEmpty : it->second;
}

std::string JsonVal::as_str(const std::string& def) const {
    if (type == String) return str;
    if (type == Number) return std::to_string(static_cast<int64_t>(num));
    if (type == Bool) return b ? "true" : "false";
    return def;
}

int64_t JsonVal::as_int(int64_t def) const {
    if (type == Number) return static_cast<int64_t>(num);
    if (type == String && !str.empty()) return std::strtoll(str.c_str(), nullptr, 10);
    if (type == Bool) return b ? 1 : 0;
    return def;
}

bool JsonVal::as_bool(bool def) const {
    if (type == Bool) return b;
    if (type == Number) return num != 0.0;
    if (type == String) return str == "true" || str == "1";
    return def;
}

namespace {
struct JsonCursor {
    const std::string& s;
    size_t i = 0;

    void ws() {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
    }

    bool parse_str(std::string& out) {
        if (i >= s.size() || s[i] != '"') return false;
        ++i;
        out.clear();
        while (i < s.size()) {
            char c = s[i++];
            if (c == '"') return true;
            if (c == '\\' && i < s.size()) {
                char e = s[i++];
                switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u':
                        if (i + 4 <= s.size()) {
                            unsigned int cp = std::strtoul(s.substr(i, 4).c_str(), nullptr, 16);
                            i += 4;
                            if (cp < 0x80) out.push_back(static_cast<char>(cp));
                            else if (cp < 0x800) {
                                out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                                out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                            } else {
                                out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                                out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                                out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                            }
                        }
                        break;
                    default: out.push_back(e); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool parse_val(JsonVal& out) {
        ws();
        if (i >= s.size()) return false;
        char c = s[i];
        if (c == '"') {
            out.type = JsonVal::String;
            return parse_str(out.str);
        }
        if (c == '{') {
            ++i;
            out.type = JsonVal::Object;
            ws();
            if (i < s.size() && s[i] == '}') { ++i; return true; }
            while (i < s.size()) {
                ws();
                std::string k;
                if (!parse_str(k)) return false;
                ws();
                if (i >= s.size() || s[i] != ':') return false;
                ++i;
                JsonVal v;
                if (!parse_val(v)) return false;
                out.obj[k] = std::move(v);
                ws();
                if (i < s.size() && s[i] == ',') { ++i; continue; }
                if (i < s.size() && s[i] == '}') { ++i; return true; }
                return false;
            }
            return false;
        }
        if (c == '[') {
            ++i;
            out.type = JsonVal::Array;
            ws();
            if (i < s.size() && s[i] == ']') { ++i; return true; }
            while (i < s.size()) {
                JsonVal v;
                if (!parse_val(v)) return false;
                out.arr.push_back(std::move(v));
                ws();
                if (i < s.size() && s[i] == ',') { ++i; continue; }
                if (i < s.size() && s[i] == ']') { ++i; return true; }
                return false;
            }
            return false;
        }
        if (s.compare(i, 4, "true") == 0) { out.type = JsonVal::Bool; out.b = true; i += 4; return true; }
        if (s.compare(i, 5, "false") == 0) { out.type = JsonVal::Bool; out.b = false; i += 5; return true; }
        if (s.compare(i, 4, "null") == 0) { out.type = JsonVal::Null; i += 4; return true; }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            char* endp = nullptr;
            out.type = JsonVal::Number;
            out.num = std::strtod(s.c_str() + i, &endp);
            if (endp == s.c_str() + i) return false;
            i = static_cast<size_t>(endp - s.c_str());
            return true;
        }
        return false;
    }
};
} // namespace

bool ParseJson(const std::string& text, JsonVal& out) {
    JsonCursor cur{text, 0};
    return cur.parse_val(out);
}

const std::vector<BundlePreset>& GetBundlePresets() {
    static const std::vector<BundlePreset> kPresets = {
        {"Keep Original", ""},
        {"Zalo (Default)", "vn.com.vng.zingalo"},
        {"ZaloPay", "vn.com.vng.zalopay"},
        {"Facebook", "com.facebook.Facebook"},
        {"Messenger", "com.facebook.Messenger"},
        {"Threads", "com.burbn.barcelona"},
        {"X (Twitter)", "com.atebits.Tweetie2"},
        {"WhatsApp", "net.whatsapp.WhatsApp"},
        {"YouTube", "com.google.ios.youtube"},
        {"Google Search", "com.google.GoogleMobile"},
        {"Google Chrome", "com.google.chrome.ios"},
        {"Gmail", "com.google.Gmail"},
        {"Google Maps", "com.google.Maps"},
        {"Google Drive", "com.google.Drive"},
        {"Google Photos", "com.google.photos"},
        {"Google Meet", "com.google.meetings"},
        {"MB Bank", "com.mbmobile"},
        {"VietinBank iPay", "com.vietinbank.mobilebanking"},
        {"TPBank Mobile", "com.fpt.tpb.emobile"},
        {"Agribank Plus", "com.vnp.Agribank"},
        {"Viettel Tammi", "com.viettel.ttcntt.viettelapp"},
        {"Lien Quan Mobile", "com.garena.game.kgvn"},
        {"PUBG Global", "com.tencent.ig"}
    };
    return kPresets;
}

std::string UrlEncode(const std::string& s) {
    static const char kHex[] = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0xF]);
            out.push_back(kHex[c & 0xF]);
        }
    }
    return out;
}

static std::string ToLowerStr(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

static std::string TrimStr(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string ResolveVietQrBankBin(const std::string& bank) {
    struct BankEntry { const char* key; const char* bin; };
    static const BankEntry kBanks[] = {
        {"MBBANK", "970422"}, {"MB", "970422"}, {"QUANDOI", "970422"},
        {"VIETCOMBANK", "970436"}, {"VCB", "970436"},
        {"ACB", "970416"},
        {"TECHCOMBANK", "970407"}, {"TCB", "970407"},
        {"BIDV", "970418"},
        {"VIETINBANK", "970415"}, {"ICB", "970415"},
        {"VPBANK", "970432"},
        {"TPBANK", "970423"},
        {"SACOMBANK", "970403"}, {"STB", "970403"},
        {"AGRIBANK", "970405"},
        {"VIB", "970441"},
        {"EXIMBANK", "970431"},
        {"MSB", "970426"},
        {"OCB", "970448"},
        {"SHB", "970443"},
        {"HDBANK", "970437"},
        {"SEABANK", "970440"}, {"SEAB", "970440"},
        {"LPBANK", "970449"},
        {"CAKE", "546034"},
        {"TIMO", "963388"},
    };
    std::string up = bank;
    for (char& c : up) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (up.size() == 6 && std::all_of(up.begin(), up.end(), ::isdigit)) return up;
    for (const auto& e : kBanks) {
        if (up.find(e.key) != std::string::npos) return e.bin;
    }
    return "970422";
}

static std::string EmvTlv(const std::string& id, const std::string& val) {
    char lenBuf[4]{};
    std::snprintf(lenBuf, sizeof(lenBuf), "%02zu", val.size());
    return id + lenBuf + val;
}

static uint16_t Crc16Ccitt(const std::string& s) {
    uint16_t crc = 0xFFFF;
    for (unsigned char b : s) {
        crc ^= static_cast<uint16_t>(b) << 8;
        for (int i = 0; i < 8; ++i) {
            crc = (crc & 0x8000) ? static_cast<uint16_t>((crc << 1) ^ 0x1021) : static_cast<uint16_t>(crc << 1);
        }
    }
    return crc;
}

std::string BuildVietQrPayload(const std::string& bank_bin, const std::string& account_no, int64_t amount, const std::string& memo) {
    std::string benef = EmvTlv("00", bank_bin) + EmvTlv("01", account_no);
    std::string merchant = EmvTlv("00", "A000000727") + EmvTlv("01", benef) + EmvTlv("02", "QRIBFTTA");
    std::string body =
        EmvTlv("00", "01") +
        EmvTlv("01", amount > 0 ? "12" : "11") +
        EmvTlv("38", merchant) +
        EmvTlv("53", "704") +
        (amount > 0 ? EmvTlv("54", std::to_string(amount)) : "") +
        EmvTlv("58", "VN") +
        (!memo.empty() ? EmvTlv("62", EmvTlv("08", memo)) : "") +
        "6304";
    uint16_t crc = Crc16Ccitt(body);
    char crcBuf[8]{};
    std::snprintf(crcBuf, sizeof(crcBuf), "%04X", crc);
    return body + crcBuf;
}

std::string FormatVnd(int64_t amount) {
    std::string s = std::to_string(amount);
    std::string out;
    int cnt = 0;
    for (auto it = s.rbegin(); it != s.rend(); ++it) {
        if (cnt > 0 && cnt % 3 == 0) out.push_back(',');
        out.push_back(*it);
        ++cnt;
    }
    std::reverse(out.begin(), out.end());
    return out + " VND";
}

VMP_NOINLINE static void ReadInternetStreamFast(HINTERNET hUrl, std::string& out_body) {
    char buf[8192];
    DWORD rd = 0;
    while (InternetReadFile(hUrl, buf, sizeof(buf), &rd) && rd > 0) {
        out_body.append(buf, rd);
    }
}

VMP_NOINLINE bool HttpGetRaw(const std::string& url, const std::string& headers, int* out_http_code, std::string& out_body, uint32_t timeout_ms) {
    VMP_BEGIN_ULTRA("AutoSign_HttpGetRaw");
    bool ok = false;
    do {
        protect::VerifyRuntimeIntegrity();
        out_body.clear();
        if (out_http_code) *out_http_code = 0;
        std::string ua = OBF("Mozilla/5.0 (Windows NT 10.0; Win64; x64)");
        HINTERNET hNet = InternetOpenA(ua.c_str(), INTERNET_OPEN_TYPE_DIRECT, nullptr, nullptr, 0);
        if (!hNet) break;

        DWORD to = timeout_ms;
        InternetSetOptionA(hNet, INTERNET_OPTION_CONNECT_TIMEOUT, &to, sizeof(to));
        InternetSetOptionA(hNet, INTERNET_OPTION_RECEIVE_TIMEOUT, &to, sizeof(to));

        DWORD flags = INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_PRAGMA_NOCACHE | INTERNET_FLAG_NO_UI;
        if (url.rfind(OBF("https://"), 0) == 0) flags |= INTERNET_FLAG_SECURE;

        HINTERNET hUrl = InternetOpenUrlA(hNet, url.c_str(), headers.empty() ? nullptr : headers.c_str(),
                                          headers.empty() ? 0 : static_cast<DWORD>(headers.size()), flags, 0);
        if (!hUrl) {
            InternetCloseHandle(hNet);
            break;
        }

        DWORD status = 0, slen = sizeof(status);
        if (HttpQueryInfoA(hUrl, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &status, &slen, nullptr)) {
            if (out_http_code) *out_http_code = static_cast<int>(status);
        }

        ReadInternetStreamFast(hUrl, out_body);
        InternetCloseHandle(hUrl);
        InternetCloseHandle(hNet);
        ok = true;
    } while (false);
    VMP_END();
    return ok;
}

VMP_NOINLINE bool VerifySerialOnHellochoi(const std::string& serial, std::string& out_status) {
    VMP_BEGIN_ULTRA("AutoSign_VerifySerial");
#ifdef VT_TEST_SKIP_SERIAL_CHECK
    (void)serial;
    out_status = OBF("ok");
    VMP_END();
    return true;
#endif
    protect::VerifyRuntimeIntegrity();
    bool verified = false;
    do {
        std::string sn = TrimStr(serial);
        if (sn.empty()) { out_status = OBF("unregistered"); break; }

        int code = 0;
        std::string body;
        std::string url = GetSerialEndpoint() + UrlEncode(sn) + OBF("&_t=") + std::to_string(GetTickCount64());
        if (!HttpGetRaw(url, OBF("Cache-Control: no-cache, no-store\r\nPragma: no-cache\r\n"), &code, body, 10000)) {
            out_status = OBF("network_error");
            break;
        }
        std::string low = ToLowerStr(TrimStr(body));
        if (code >= 400 || low.find(OBF("<html")) != std::string::npos || low.find(OBF("<!doctype")) != std::string::npos || low.find(OBF("error")) != std::string::npos) {
            out_status = OBF("server_error");
            break;
        }
        if (low.empty() || low.find(OBF("unregistered")) != std::string::npos || low.find(OBF("not")) != std::string::npos ||
            low == OBF("false") || low == OBF("no") || low == OBF("null")) {
            out_status = OBF("unregistered");
            break;
        }
        out_status = OBF("ok");
        verified = true;
    } while (false);
    VMP_END();
    return verified;
}

VMP_NOINLINE bool GatewayCallJson(const std::string& query, JsonVal& out_json, uint32_t timeout_ms) {
    VMP_BEGIN_ULTRA("AutoSign_GatewayCallJson");
    protect::VerifyRuntimeIntegrity();
    bool ok = false;
    std::string url = GetGatewayEndpoint() + OBF("?") + query + OBF("&portal=pc");
    int code = 0;
    std::string body;
    if (HttpGetRaw(url, OBF("Accept: application/json\r\nCache-Control: no-cache\r\n"), &code, body, timeout_ms)) {
        ok = ParseJson(body, out_json);
    }
    VMP_END();
    return ok;
}

EmbeddedIpaInfo ProbeEmbeddedIpa() {
    EmbeddedIpaInfo info;
    wchar_t exePath[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    HANDLE h = CreateFileW(exePath, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return info;

    LARGE_INTEGER fsz{};
    if (!GetFileSizeEx(h, &fsz) || fsz.QuadPart < 24) {
        CloseHandle(h);
        return info;
    }

    LARGE_INTEGER pos{};
    pos.QuadPart = fsz.QuadPart - 24;
    SetFilePointerEx(h, pos, nullptr, FILE_BEGIN);

    uint8_t trailer[24]{};
    DWORD rd = 0;
    if (ReadFile(h, trailer, 24, &rd, nullptr) && rd == 24) {
        std::string magic = OBF("67CRIPA1");
        if (std::memcmp(trailer + 16, magic.data(), 8) == 0) {
            uint64_t size = 0, seed = 0;
            std::memcpy(&size, trailer, 8);
            std::memcpy(&seed, trailer + 8, 8);
            if (size > 0 && size <= static_cast<uint64_t>(fsz.QuadPart - 24)) {
                info.mode = 1;
                info.payload_size = size;
                info.seed = seed;
                info.payload_offset = static_cast<uint64_t>(fsz.QuadPart - 24 - size);
            }
        }
    }
    CloseHandle(h);
    return info;
}

bool ExtractEmbeddedIpaToFile(const EmbeddedIpaInfo& info, const std::wstring& out_path) {
    if (info.mode != 1 || info.payload_size == 0) return false;
    wchar_t exePath[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    HANDLE hIn = CreateFileW(exePath, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hIn == INVALID_HANDLE_VALUE) return false;

    LARGE_INTEGER pos{};
    pos.QuadPart = static_cast<LONGLONG>(info.payload_offset);
    if (!SetFilePointerEx(hIn, pos, nullptr, FILE_BEGIN)) {
        CloseHandle(hIn);
        return false;
    }

    HANDLE hOut = CreateFileW(out_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hOut == INVALID_HANDLE_VALUE) {
        CloseHandle(hIn);
        return false;
    }

    uint64_t x = info.seed ? info.seed : 0x9E3779B97F4A7C15ULL;
    uint8_t key[64]{};
    for (int i = 0; i < 64; i += 8) {
        x ^= x >> 12;
        x ^= x << 25;
        x ^= x >> 27;
        uint64_t v = x * 0x2545F4914F6CDD1DULL;
        for (int b = 0; b < 8; ++b) key[i + b] = static_cast<uint8_t>((v >> (b * 8)) & 0xFF);
    }

    std::vector<uint8_t> buf(65536);
    uint64_t rem = info.payload_size;
    uint64_t offset = 0;
    bool ok = true;
    while (rem > 0) {
        DWORD toRead = static_cast<DWORD>(rem > buf.size() ? buf.size() : rem);
        DWORD rd = 0;
        if (!ReadFile(hIn, buf.data(), toRead, &rd, nullptr) || rd == 0) { ok = false; break; }
        for (DWORD i = 0; i < rd; ++i) {
            buf[i] ^= key[(offset + i) & 63];
        }
        DWORD wr = 0;
        if (!WriteFile(hOut, buf.data(), rd, &wr, nullptr) || wr != rd) { ok = false; break; }
        offset += rd;
        rem -= rd;
    }

    CloseHandle(hOut);
    CloseHandle(hIn);
    if (!ok) DeleteFileW(out_path.c_str());
    return ok;
}

Manager& Manager::Instance() {
    static Manager mgr;
    return mgr;
}

Manager::~Manager() {
    Cancel();
    if (worker_.joinable()) worker_.join();
}

void Manager::SetCallbacks(LogFn log_fn, FlowFn flow_fn) {
    std::lock_guard<std::mutex> lk(mtx_);
    log_fn_ = std::move(log_fn);
    flow_fn_ = std::move(flow_fn);
}

FlowSnapshot Manager::Snapshot() const {
    std::lock_guard<std::mutex> lk(mtx_);
    return snap_;
}

void Manager::Log(const std::string& msg) {
    LogFn fn;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        fn = log_fn_;
    }
    if (fn) fn(msg);
}

void Manager::Notify() {
    FlowFn fn;
    FlowSnapshot copy;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        fn = flow_fn_;
        copy = snap_;
    }
    if (fn) fn(copy);
}

void Manager::SetStage(SignStage st, int prog, const std::wstring& title, const std::wstring& sub) {
    if (cancel_.load()) return;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        snap_.stage = st;
        snap_.progress = prog;
        snap_.title = title;
        snap_.subtitle = sub;
        snap_.error_detail.clear();
    }
    Notify();
}

void Manager::SetError(const std::wstring& title, const std::wstring& detail) {
    if (cancel_.load()) return;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        snap_.stage = SignStage::Error;
        snap_.has_payment = false;
        snap_.title = title;
        snap_.error_detail = detail;
    }
    Notify();
}

bool Manager::SleepInterruptibleMs(int ms) {
    int left = ms;
    while (left > 0) {
        if (cancel_.load()) return false;
        int step = left > 100 ? 100 : left;
        Sleep(static_cast<DWORD>(step));
        left -= step;
    }
    return !cancel_.load();
}

void Manager::Cancel() {
    cancel_.store(true);
    busy_.store(false);
    {
        std::lock_guard<std::mutex> lk(mtx_);
        snap_ = FlowSnapshot{};
    }
    Notify();
}

static std::wstring GetExeDirW() {
    wchar_t buf[MAX_PATH]{};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring s(buf);
    size_t pos = s.find_last_of(L"\\/");
    return pos == std::wstring::npos ? L"." : s.substr(0, pos);
}

static bool RunHiddenCmd(std::wstring cmd, DWORD timeout_ms = 60000) {
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        return false;
    }
    WaitForSingleObject(pi.hProcess, timeout_ms);
    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return exitCode == 0;
}

static bool ExtractZipToDir(const std::wstring& zip_path, const std::wstring& dest_dir) {
    CreateDirectoryW(dest_dir.c_str(), nullptr);
    std::wstring tarCmd = L"tar.exe -xf \"" + zip_path + L"\" -C \"" + dest_dir + L"\"";
    if (RunHiddenCmd(tarCmd)) return true;
    std::wstring psCmd = L"powershell.exe -NoProfile -NonInteractive -Command \"Expand-Archive -LiteralPath '" +
                         zip_path + L"' -DestinationPath '" + dest_dir + L"' -Force\"";
    return RunHiddenCmd(psCmd);
}

bool Manager::EnsureZsignTool(std::wstring& out_zsign) {
    SetStage(SignStage::PreparingSigner, 25, L"Preparing Signing Engine", L"Initializing embedded signing module...");

    wchar_t tmpDir[MAX_PATH]{};
    GetTempPathW(MAX_PATH, tmpDir);
    std::wstring tempZsign = std::wstring(tmpDir) + L"thp_zsign.exe";

    // Extract embedded zsign.exe resource (ID 401, RT_RCDATA) into %TEMP%
    HRSRC hRes = FindResourceW(nullptr, MAKEINTRESOURCEW(401), MAKEINTRESOURCEW(10));
    if (hRes) {
        DWORD sz = SizeofResource(nullptr, hRes);
        HGLOBAL hMem = LoadResource(nullptr, hRes);
        const void* ptr = hMem ? LockResource(hMem) : nullptr;
        if (ptr && sz > 10000) {
            WIN32_FILE_ATTRIBUTE_DATA fad{};
            bool existsSame = GetFileAttributesExW(tempZsign.c_str(), GetFileExInfoStandard, &fad) &&
                              !(fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
                              fad.nFileSizeLow == sz;
            if (existsSame || ng::write_file(ng::w_to_utf8(tempZsign), ptr, sz)) {
                out_zsign = tempZsign;
                return true;
            }
        }
    }

    // Fallback: download into %TEMP% if resource missing
    Log("[AUTO SIGN] Fetching signing module...");
    SetStage(SignStage::PreparingSigner, 28, L"Preparing Signing Engine", L"Fetching required signing module...");
    std::string zipData;
    int code = 0;
    if (!HttpGetRaw(GetZsignUrl(), "", &code, zipData, 60000) || code >= 400 || zipData.size() < 10000) {
        Log("[ERROR] Failed to prepare signing engine!");
        return false;
    }
    std::wstring extDir = ng::utf8_to_w(ng::make_temp_dir("thp_zsign_"));
    std::wstring zipPath = extDir + L"\\zsign.zip";
    if (!ng::write_file(ng::w_to_utf8(zipPath), zipData.data(), zipData.size())) return false;
    ExtractZipToDir(zipPath, extDir);
    DeleteFileW(zipPath.c_str());

    std::wstring zsignPath = extDir + L"\\zsign.exe";
    if (GetFileAttributesW(zsignPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        out_zsign = zsignPath;
        return true;
    }
    return false;
}

static bool FindFirstFileWithExt(const std::wstring& dir, const std::wstring& ext, std::wstring& out_file) {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + L"\\*" + ext).c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            out_file = dir + L"\\" + fd.cFileName;
            FindClose(h);
            return true;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return false;
}

static bool ProvMatchesUdidOrEnterprise(const std::wstring& provPath, const std::string& udid) {
    std::vector<uint8_t> buf;
    if (!ng::read_file(ng::w_to_utf8(provPath), buf) || buf.empty()) return false;
    std::string raw(buf.begin(), buf.end());
    if (raw.find("ProvisionsAllDevices") != std::string::npos) return true;
    if (!udid.empty() && raw.find(udid) != std::string::npos) return true;
    return false;
}

static bool LoadCertFromDir(const std::wstring& dir, const std::string& udid, bool checkUdid, CertBundle& out_cert) {
    if (GetFileAttributesW(dir.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
    std::wstring p12, prov;
    if (!FindFirstFileWithExt(dir, L".p12", p12) || !FindFirstFileWithExt(dir, L".mobileprovision", prov)) return false;
    if (checkUdid && !ProvMatchesUdidOrEnterprise(prov, udid)) return false;
    out_cert.p12_path = p12;
    out_cert.prov_path = prov;
    std::wstring txt;
    if (FindFirstFileWithExt(dir, L".txt", txt)) {
        std::vector<uint8_t> buf;
        if (ng::read_file(ng::w_to_utf8(txt), buf)) {
            out_cert.password = TrimStr(std::string(buf.begin(), buf.end()));
        }
    }
    if (out_cert.password.empty()) out_cert.password = "1";
    out_cert.udid = udid;
    out_cert.valid = true;
    return true;
}

static bool CheckSignedAppOnDevice(const std::string& udid, std::string& out_bundle) {
    out_bundle.clear();
    ng::Device dev;
    if (!dev.open(udid)) return false;
    ng::SocketStream inst;
    if (!dev.connect_service("com.apple.mobile.installation_proxy", inst)) return false;

    ng::PlistNode opts = ng::PlistNode::make_dict();
    opts.set("ApplicationType", ng::PlistNode::make_string("User"));
    ng::PlistNode req = ng::PlistNode::make_dict();
    req.set("Command", ng::PlistNode::make_string("Lookup"));
    req.set("ClientOptions", opts);
    if (!inst.send_plist(req)) return false;

    ng::PlistNode resp;
    if (!inst.recv_plist(resp)) return false;
    auto* lookup = resp.get("LookupResult");
    if (!lookup) return false;

    for (const auto& kv : lookup->dict_val) {
        auto* disp = kv.second.get("CFBundleDisplayName");
        auto* exe = kv.second.get("CFBundleExecutable");
        if (kv.first.rfind("com.vtool.", 0) == 0 ||
            (disp && disp->as_string() == "VTool USB") ||
            (exe && exe->as_string() == "VToolProc")) {
            out_bundle = kv.first;
            return true;
        }
    }
    const std::string preferred[] = {
        OBF("com.vtool.hiddenpro.app"),
        OBF("com.vtool.ios.selfhost"),
        OBF("app.purple5627.alfalfa4117"),
        OBF("com.thaigsmpro.thaihiddenpro"),
        OBF("com.tuanem.test.iostest")
    };
    for (const auto& bid : preferred) {
        if (lookup->get(bid) != nullptr) {
            out_bundle = bid;
            return true;
        }
    }
    return false;
}

bool Manager::FindMatchingLocalCert(const std::string& udid, CertBundle& out_cert) {
    std::wstring dir = GetExeDirW();
    std::wstring certsDir = dir + L"\\certs";
    if (GetFileAttributesW(certsDir.c_str()) == INVALID_FILE_ATTRIBUTES) {
        certsDir = L".\\certs";
        if (GetFileAttributesW(certsDir.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
    }

    std::wstring wUdid = ng::utf8_to_w(udid);
    // 1. Check per-UDID unpacked cert folders first (reuses previously purchased cert!)
    const std::wstring perUdidDirs[] = {
        certsDir + L"\\unpacked_" + wUdid,
        certsDir + L"\\" + wUdid
    };
    for (const auto& d : perUdidDirs) {
        if (LoadCertFromDir(d, udid, false, out_cert)) {
            Log("[AUTO SIGN] Reusing existing device certificate (" + ng::w_to_utf8(out_cert.p12_path) + ")");
            return true;
        }
    }

    // 2. Check per-UDID zip archive (certs\<udid>.zip)
    std::wstring udidZip = certsDir + L"\\" + wUdid + L".zip";
    if (GetFileAttributesW(udidZip.c_str()) != INVALID_FILE_ATTRIBUTES) {
        std::wstring extDir = certsDir + L"\\unpacked_" + wUdid;
        CreateDirectoryW(extDir.c_str(), nullptr);
        if (ExtractZipToDir(udidZip, extDir) && LoadCertFromDir(extDir, udid, false, out_cert)) {
            Log("[AUTO SIGN] Reusing cached UDID zip certificate (" + ng::w_to_utf8(udidZip) + ")");
            return true;
        }
    }

    // 3. Check loose .p12 + .mobileprovision in certs folder (must match UDID or enterprise)
    if (LoadCertFromDir(certsDir, udid, true, out_cert)) {
        Log("[AUTO SIGN] Using matching local certificate (" + ng::w_to_utf8(out_cert.p12_path) + ")");
        return true;
    }

    // 4. Check any .zip in certs folder
    std::wstring zipFile;
    if (FindFirstFileWithExt(certsDir, L".zip", zipFile)) {
        std::wstring extDir = ng::utf8_to_w(ng::make_temp_dir("thp_cert_"));
        if (ExtractZipToDir(zipFile, extDir) && LoadCertFromDir(extDir, udid, true, out_cert)) {
            Log("[AUTO SIGN] Using matching local zip certificate (" + ng::w_to_utf8(zipFile) + ")");
            return true;
        }
    }
    return false;
}

bool Manager::ObtainOrBuyCert(const std::string& udid, const std::string& serial, const std::string& device_type, CertBundle& out_cert, bool use_cert_ipa) {
    protect::VerifyRuntimeIntegrity();
    SetStage(SignStage::PreparingCert, 35, L"Preparing Device License",
             L"Verifying device authorization on server...");
    Log("[AUTO SIGN] Verifying device authorization on server...");

    std::string devName = (device_type == "ipad") ? "iPad" : "iPhone";
    std::string devModel;
    {
        ng::Device dev;
        if (dev.open(udid)) {
            if (!dev.device_name.empty()) devName = dev.device_name;
            if (!dev.product_type.empty()) devModel = dev.product_type;
        }
    }
    JsonVal resp;
    if (use_cert_ipa) {
        std::string url = GetCertIpaEndpoint() + OBF("?action=issue&portal=pc&udid=") + UrlEncode(udid) +
                          OBF("&serial=") + UrlEncode(serial) +
                          OBF("&device=") + UrlEncode(device_type) +
                          OBF("&device_name=") + UrlEncode(devName);
        int code = 0;
        std::string body;
        if (!HttpGetRaw(url, OBF("Accept: application/json\r\nCache-Control: no-cache\r\n"), &code, body, 45000) ||
            !ParseJson(body, resp)) {
            Log("[ERROR] Cannot connect to server gateway!");
            SetError(L"Server Connection Error", L"Unable to reach V-Tool Hidden Pro server.");
            return false;
        }
    } else {
        std::string q = OBF("action=create&udid=") + UrlEncode(udid) +
                        OBF("&serial=") + UrlEncode(serial) +
                        OBF("&device=") + UrlEncode(device_type) +
                        OBF("&device_name=") + UrlEncode(devName) +
                        OBF("&model=") + UrlEncode(devModel);
        if (!GatewayCallJson(q, resp)) {
            Log("[ERROR] Cannot connect to server gateway!");
            SetError(L"Server Connection Error", L"Unable to reach V-Tool Hidden Pro server.");
            return false;
        }
    }

    std::string err = resp.get(OBF("error")).as_str();
    if (!err.empty()) {
        Log("[ERROR] Server error: " + err);
        SetError(L"Server Authorization Error", ng::utf8_to_w(err));
        return false;
    }

    std::string state = resp.get(OBF("state")).as_str();
    if (state == OBF("need_payment")) {
        std::string pay_code = resp.get(OBF("pay_code")).as_str();
        std::string bank_code = resp.get(OBF("bank_code")).as_str("MBBANK");
        std::string bank_disp = resp.get(OBF("bank_display")).as_str(bank_code);
        std::string acc_no = resp.get(OBF("account_no")).as_str();
        std::string acc_name = resp.get(OBF("account_name")).as_str();
        std::string memo = resp.get(OBF("memo")).as_str();
        int64_t amount = resp.get(OBF("amount")).as_int(0);
        if (acc_no.empty() || memo.empty() || amount <= 0) {
            Log("[ERROR] Invalid bank configuration returned by server.");
            SetError(L"Bank Config Error", L"Invalid VietQR bank details returned by server.");
            return false;
        }
        std::string qr = BuildVietQrPayload(ResolveVietQrBankBin(bank_code), acc_no, amount, memo);
        {
            std::lock_guard<std::mutex> lk(mtx_);
            snap_.has_payment = true;
            snap_.pay_code = pay_code;
            snap_.bank_code = bank_code;
            snap_.bank_display = bank_disp;
            snap_.account_no = acc_no;
            snap_.account_name = acc_name;
            snap_.memo = memo;
            snap_.amount = amount;
            snap_.qr_payload = qr;
            snap_.remaining_sec = 900;
        }
        SetStage(SignStage::WaitingPayment, 45, L"VietQR Certificate Payment",
                 ng::utf8_to_w("Scan QR with Banking App (" + FormatVnd(amount) + ")"));
        Log("[PAYMENT] Auto VietQR: " + FormatVnd(amount) + " | " + bank_disp + " (" + acc_no + ") | Memo: " + memo);

        for (int sec = 900; sec > 0; sec -= 3) {
            if (!SleepInterruptibleMs(3000)) {
                Log("[PAYMENT] Payment request cancelled by user.");
                return false;
            }
            {
                std::lock_guard<std::mutex> lk(mtx_);
                snap_.remaining_sec = sec;
            }
            Notify();

            JsonVal poll;
            std::string pq = OBF("action=poll&pay_code=") + UrlEncode(pay_code) + OBF("&udid=") + UrlEncode(udid);
            if (!GatewayCallJson(pq, poll)) continue;
            if (cancel_.load()) return false;
            std::string pstate = poll.get(OBF("state")).as_str();
            if (pstate == OBF("ready")) {
                resp = poll;
                state = OBF("ready");
                break;
            }
            if (pstate == OBF("issuing") || pstate == OBF("buying")) {
                SetStage(SignStage::IssuingCert, 55, L"Payment Received!", L"Issuing Apple certificate...");
            }
            if (pstate == OBF("failed") || pstate == OBF("error")) {
                std::string perr = poll.get(OBF("error")).as_str("Gateway error");
                Log("[ERROR] " + perr);
                SetError(L"Payment Verification Error", ng::utf8_to_w(perr));
                return false;
            }
        }
        if (state != OBF("ready")) {
            Log("[ERROR] VietQR payment timed out (15 minutes).");
            SetError(L"VietQR Payment Timed Out", L"15:00 payment window expired. Click Retry to generate a new QR.");
            return false;
        }
    }

    if (state == OBF("issuing") || state == OBF("buying")) {
        std::string pay_code = resp.get(OBF("pay_code")).as_str();
        SetStage(SignStage::IssuingCert, 50, L"Issuing Apple Certificate",
                 L"Serial verified. Issuing developer certificate on server...");
        Log("[AUTO SIGN] Waiting for certificate issuance (order: " + pay_code + ")...");
        for (int sec = 600; sec > 0; sec -= 3) {
            if (!SleepInterruptibleMs(3000)) {
                Log("[AUTO SIGN] Certificate issuance wait cancelled by user.");
                return false;
            }
            if (pay_code.empty()) break;
            JsonVal poll;
            std::string pq = OBF("action=poll&pay_code=") + UrlEncode(pay_code) + OBF("&udid=") + UrlEncode(udid);
            if (!GatewayCallJson(pq, poll)) continue;
            if (cancel_.load()) return false;
            std::string pstate = poll.get(OBF("state")).as_str();
            if (pstate == OBF("ready")) {
                resp = poll;
                state = OBF("ready");
                break;
            }
            if (pstate == OBF("failed") || pstate == OBF("error")) {
                std::string perr = poll.get(OBF("error")).as_str("Certificate issuance failed");
                Log("[ERROR] " + perr);
                SetError(L"Certificate Issuance Failed", ng::utf8_to_w(perr));
                return false;
            }
        }
        if (state != OBF("ready")) {
            Log("[ERROR] Certificate issuance timed out.");
            SetError(L"Certificate Issuance Timed Out", L"Certificate is still processing on server. Click Start Process again shortly.");
            return false;
        }
    }

    if (state == OBF("ready")) {
        std::string dl_url = resp.get(OBF("direct_url")).as_str();
        if (dl_url.empty()) dl_url = resp.get(OBF("download_url")).as_str();
        if (dl_url.empty()) {
            SetError(L"Certificate Issuance Failed", L"Gateway returned ready without download_url.");
            return false;
        }
        Log("[AUTO SIGN] Downloading certificate from gateway...");
        SetStage(SignStage::IssuingCert, 62, L"Downloading Apple Certificate", L"Downloading & extracting certificate archive...");
        std::string zipBytes;
        int dlCode = 0;
        if (!HttpGetRaw(dl_url, "", &dlCode, zipBytes, 30000) || dlCode >= 400 || zipBytes.size() < 100) {
            Log("[ERROR] Failed to download certificate archive.");
            SetError(L"Certificate Download Error", L"Failed to download certificate package.");
            return false;
        }
        std::wstring certRoot = ng::utf8_to_w(ng::make_temp_dir("thp_cert_"));
        std::wstring zipPath = certRoot + L"\\cert.zip";
        if (!ng::write_file(ng::w_to_utf8(zipPath), zipBytes.data(), zipBytes.size()) ||
            !ExtractZipToDir(zipPath, certRoot)) {
            Log("[ERROR] Failed to extract .p12 / .mobileprovision certificate files.");
            SetError(L"Certificate Download Error", L"Failed to extract the newly issued certificate.");
            return false;
        }
        DeleteFileW(zipPath.c_str());

        std::wstring p12, prov, txt;
        if (!FindFirstFileWithExt(certRoot, L".p12", p12) || !FindFirstFileWithExt(certRoot, L".mobileprovision", prov)) {
            Log("[ERROR] Downloaded certificate archive is invalid or missing .p12/.mobileprovision.");
            SetError(L"Invalid Certificate", L"Downloaded certificate package is invalid or corrupted.");
            return false;
        }
        out_cert.p12_path = p12;
        out_cert.prov_path = prov;
        if (FindFirstFileWithExt(certRoot, L".txt", txt)) {
            std::vector<uint8_t> buf;
            if (ng::read_file(ng::w_to_utf8(txt), buf)) {
                out_cert.password = TrimStr(std::string(buf.begin(), buf.end()));
            }
        }
        if (out_cert.password.empty()) out_cert.password = "1";
        out_cert.udid = udid;
        out_cert.valid = true;
        Log("[SUCCESS] Certificate downloaded & verified.");
        return true;
    }

    SetError(L"Certificate Issuance Failed", L"Unexpected gateway state.");
    return false;
}

static uint16_t rd16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}
static uint32_t rd32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
static void wr16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
}
static void wr32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFF);
}

// iOS StreamingUnzipper rejects directory entries compressed with DEFLATE (method=8).
// Rewrite ZIP in-memory so directory entries use STORE (method=0, size=0, crc=0).
static bool NormalizeZipDirEntries(const std::wstring& ipaPath) {
    std::vector<uint8_t> raw;
    if (!ng::read_file(ng::w_to_utf8(ipaPath), raw) || raw.size() < 22) return false;

    size_t eocd = std::string::npos;
    size_t minSearch = raw.size() > 65557 ? raw.size() - 65557 : 0;
    for (size_t i = raw.size() - 22; i >= minSearch; --i) {
        if (rd32(&raw[i]) == 0x06054b50u) {
            eocd = i;
            break;
        }
        if (i == 0) break;
    }
    if (eocd == std::string::npos) return false;

    uint16_t total = rd16(&raw[eocd + 10]);
    uint32_t cdOff = rd32(&raw[eocd + 16]);
    if (cdOff >= eocd) return false;

    std::vector<uint8_t> out;
    out.reserve(raw.size());
    std::vector<uint8_t> newCd;
    newCd.reserve(eocd - cdOff);

    size_t pos = cdOff;
    for (uint16_t i = 0; i < total; ++i) {
        if (pos + 46 > eocd || rd32(&raw[pos]) != 0x02014b50u) return false;
        uint16_t fnLen = rd16(&raw[pos + 28]);
        uint16_t exLen = rd16(&raw[pos + 30]);
        uint16_t cmLen = rd16(&raw[pos + 32]);
        size_t cdhSize = 46 + fnLen + exLen + cmLen;
        if (pos + cdhSize > eocd) return false;

        uint32_t oldLfhOff = rd32(&raw[pos + 42]);
        if (oldLfhOff + 30 > cdOff || rd32(&raw[oldLfhOff]) != 0x04034b50u) return false;

        uint16_t lFnLen = rd16(&raw[oldLfhOff + 26]);
        uint16_t lExLen = rd16(&raw[oldLfhOff + 28]);
        uint32_t compSize = rd32(&raw[pos + 20]);
        bool isDir = (fnLen > 0 && raw[pos + 46 + fnLen - 1] == '/');

        uint32_t newLfhOff = static_cast<uint32_t>(out.size());
        std::vector<uint8_t> lfh(raw.begin() + oldLfhOff, raw.begin() + oldLfhOff + 30 + lFnLen + lExLen);
        std::vector<uint8_t> cdh(raw.begin() + pos, raw.begin() + pos + cdhSize);

        if (isDir) {
            wr16(&lfh[4], 10);
            wr16(&lfh[6], 0);
            wr16(&lfh[8], 0);
            wr32(&lfh[14], 0);
            wr32(&lfh[18], 0);
            wr32(&lfh[22], 0);
            out.insert(out.end(), lfh.begin(), lfh.end());

            wr16(&cdh[6], 10);
            wr16(&cdh[8], 0);
            wr16(&cdh[10], 0);
            wr32(&cdh[16], 0);
            wr32(&cdh[20], 0);
            wr32(&cdh[24], 0);
            wr32(&cdh[42], newLfhOff);
            newCd.insert(newCd.end(), cdh.begin(), cdh.end());
        } else {
            size_t dataStart = oldLfhOff + 30 + lFnLen + lExLen;
            if (dataStart + compSize > cdOff) return false;
            out.insert(out.end(), lfh.begin(), lfh.end());
            out.insert(out.end(), raw.begin() + dataStart, raw.begin() + dataStart + compSize);

            wr32(&cdh[42], newLfhOff);
            newCd.insert(newCd.end(), cdh.begin(), cdh.end());
        }
        pos += cdhSize;
    }

    uint32_t newCdOff = static_cast<uint32_t>(out.size());
    uint32_t newCdSize = static_cast<uint32_t>(newCd.size());
    out.insert(out.end(), newCd.begin(), newCd.end());

    std::vector<uint8_t> newEocd(raw.begin() + eocd, raw.end());
    wr32(&newEocd[12], newCdSize);
    wr32(&newEocd[16], newCdOff);
    out.insert(out.end(), newEocd.begin(), newEocd.end());

    return ng::write_file(ng::w_to_utf8(ipaPath), out.data(), out.size());
}

static bool InjectDeviceSerialIntoIpa(const std::wstring& ipa_path, const std::string& serial) {
    if (ipa_path.empty() || serial.empty()) return false;
    std::wstring tmpDir = ng::utf8_to_w(ng::make_temp_dir("thp_pl_"));
    std::wstring plistPath = tmpDir + L"\\Info.plist";
    std::wstring entryPath = tmpDir + L"\\entry.txt";
    std::wstring psExtract = tmpDir + L"\\ext.ps1";
    std::wstring psUpdate = tmpDir + L"\\upd.ps1";

    auto removeDirSimple = [&]() {
        DeleteFileW(plistPath.c_str());
        DeleteFileW(entryPath.c_str());
        DeleteFileW(psExtract.c_str());
        DeleteFileW(psUpdate.c_str());
        RemoveDirectoryW(tmpDir.c_str());
    };

    std::string extScript =
        "param($ipa,$outPlist,$outEntry)\r\n"
        "Add-Type -AssemblyName System.IO.Compression.FileSystem\r\n"
        "$z = [IO.Compression.ZipFile]::OpenRead($ipa)\r\n"
        "try {\r\n"
        "  $e = $z.Entries | Where-Object { $_.FullName -like 'Payload/*.app/Info.plist' } | Select-Object -First 1\r\n"
        "  if (-not $e) { exit 2 }\r\n"
        "  [IO.File]::WriteAllText($outEntry, $e.FullName, [Text.UTF8Encoding]::new($false))\r\n"
        "  $s = $e.Open(); $fs = [IO.File]::Create($outPlist)\r\n"
        "  $s.CopyTo($fs); $fs.Dispose(); $s.Dispose()\r\n"
        "} finally { $z.Dispose() }\r\n";
    if (!ng::write_file(ng::w_to_utf8(psExtract), extScript.data(), extScript.size())) {
        removeDirSimple();
        return false;
    }

    std::wstring cmd1 = L"powershell.exe -NoProfile -ExecutionPolicy Bypass -File \"" + psExtract +
                        L"\" \"" + ipa_path + L"\" \"" + plistPath + L"\" \"" + entryPath + L"\"";
    if (!RunHiddenCmd(cmd1, 20000)) {
        removeDirSimple();
        return false;
    }

    std::vector<uint8_t> rawPlist, rawEntry;
    if (!ng::read_file(ng::w_to_utf8(plistPath), rawPlist) || rawPlist.empty() ||
        !ng::read_file(ng::w_to_utf8(entryPath), rawEntry) || rawEntry.empty()) {
        removeDirSimple();
        return false;
    }

    ng::PlistNode root;
    if (!ng::plist_from_memory(rawPlist.data(), rawPlist.size(), root) || !root.is_dict()) {
        removeDirSimple();
        return false;
    }
    root.set("DeviceSerial", ng::PlistNode::make_string(serial));
    root.set("UIFileSharingEnabled", ng::PlistNode::make_bool(true));
    root.set("LSSupportsOpeningDocumentsInPlace", ng::PlistNode::make_bool(true));
    std::string updatedXml = ng::plist_to_xml(root);
    if (!ng::write_file(ng::w_to_utf8(plistPath), updatedXml.data(), updatedXml.size())) {
        removeDirSimple();
        return false;
    }

    std::string updScript =
        "param($ipa,$inPlist,$inEntry)\r\n"
        "Add-Type -AssemblyName System.IO.Compression.FileSystem\r\n"
        "$entryName = [IO.File]::ReadAllText($inEntry).Trim()\r\n"
        "$bytes = [IO.File]::ReadAllBytes($inPlist)\r\n"
        "$z = [IO.Compression.ZipFile]::Open($ipa, 'Update')\r\n"
        "try {\r\n"
        "  $old = $z.GetEntry($entryName)\r\n"
        "  if ($old) { $old.Delete() }\r\n"
        "  $ne = $z.CreateEntry($entryName, [IO.Compression.CompressionLevel]::Optimal)\r\n"
        "  $ns = $ne.Open(); $ns.Write($bytes, 0, $bytes.Length); $ns.Dispose()\r\n"
        "} finally { $z.Dispose() }\r\n";
    if (!ng::write_file(ng::w_to_utf8(psUpdate), updScript.data(), updScript.size())) {
        removeDirSimple();
        return false;
    }

    std::wstring cmd2 = L"powershell.exe -NoProfile -ExecutionPolicy Bypass -File \"" + psUpdate +
                        L"\" \"" + ipa_path + L"\" \"" + plistPath + L"\" \"" + entryPath + L"\"";
    bool ok = RunHiddenCmd(cmd2, 20000);
    removeDirSimple();
    return ok;
}

static bool ExtractInfoPlistFromIpa(const std::wstring& ipa_path, std::vector<uint8_t>& out_plist) {
    out_plist.clear();
    if (ipa_path.empty()) return false;
    std::wstring tmpDir = ng::utf8_to_w(ng::make_temp_dir("thp_pl_"));
    std::wstring plistPath = tmpDir + L"\\Info.plist";
    std::wstring entryPath = tmpDir + L"\\entry.txt";
    std::wstring psExtract = tmpDir + L"\\ext.ps1";
    auto cleanup = [&]() {
        DeleteFileW(plistPath.c_str());
        DeleteFileW(entryPath.c_str());
        DeleteFileW(psExtract.c_str());
        RemoveDirectoryW(tmpDir.c_str());
    };
    std::string extScript =
        "param($ipa,$outPlist,$outEntry)\r\n"
        "Add-Type -AssemblyName System.IO.Compression.FileSystem\r\n"
        "$z = [IO.Compression.ZipFile]::OpenRead($ipa)\r\n"
        "try {\r\n"
        "  $e = $z.Entries | Where-Object { $_.FullName -like 'Payload/*.app/Info.plist' } | Select-Object -First 1\r\n"
        "  if (-not $e) { exit 2 }\r\n"
        "  [IO.File]::WriteAllText($outEntry, $e.FullName, [Text.UTF8Encoding]::new($false))\r\n"
        "  $s = $e.Open(); $fs = [IO.File]::Create($outPlist)\r\n"
        "  $s.CopyTo($fs); $fs.Dispose(); $s.Dispose()\r\n"
        "} finally { $z.Dispose() }\r\n";
    if (!ng::write_file(ng::w_to_utf8(psExtract), extScript.data(), extScript.size())) {
        cleanup();
        return false;
    }
    std::wstring cmd = L"powershell.exe -NoProfile -ExecutionPolicy Bypass -File \"" + psExtract +
                        L"\" \"" + ipa_path + L"\" \"" + plistPath + L"\" \"" + entryPath + L"\"";
    if (!RunHiddenCmd(cmd, 20000)) {
        cleanup();
        return false;
    }
    bool ok = ng::read_file(ng::w_to_utf8(plistPath), out_plist) && !out_plist.empty();
    cleanup();
    return ok;
}

static std::string ExtractBundleIdFromIpa(const std::wstring& ipa_path) {
    std::vector<uint8_t> rawPlist;
    if (!ExtractInfoPlistFromIpa(ipa_path, rawPlist)) return {};
    ng::PlistNode root;
    if (!ng::plist_from_memory(rawPlist.data(), rawPlist.size(), root) || !root.is_dict()) return {};
    if (auto* bid = root.get("CFBundleIdentifier")) {
        std::string s = bid->as_string();
        if (!s.empty()) return s;
    }
    return {};
}

static std::wstring ResolveKratiusEntitlementsPath(const std::wstring& ipa_path) {
    const std::wstring names[] = {L"KratiusProc.entitlements", L"EHidden.entitlements"};
    auto tryDir = [&](const std::wstring& dir) -> std::wstring {
        if (dir.empty()) return {};
        for (const auto& n : names) {
            std::wstring p = dir + L"\\" + n;
            if (GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES) return p;
        }
        return {};
    };
    wchar_t exeBuf[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exeBuf, MAX_PATH);
    std::wstring exeDir(exeBuf);
    size_t sl = exeDir.find_last_of(L"\\/");
    if (sl != std::wstring::npos) {
        std::wstring p = tryDir(exeDir);
        if (!p.empty()) return p;
        exeDir.resize(sl);
        p = tryDir(exeDir);
        if (!p.empty()) return p;
    }
    sl = ipa_path.find_last_of(L"\\/");
    if (sl != std::wstring::npos) {
        std::wstring p = tryDir(ipa_path.substr(0, sl));
        if (!p.empty()) return p;
    }
    return {};
}

static std::string ExtractBundleIdFromProvision(const std::wstring& prov_path) {
    std::vector<uint8_t> raw;
    if (!ng::read_file(ng::w_to_utf8(prov_path), raw) || raw.empty()) return {};
    std::string s(reinterpret_cast<const char*>(raw.data()), raw.size());
    size_t k = s.find("<key>application-identifier</key>");
    if (k == std::string::npos) return {};
    size_t s1 = s.find("<string>", k);
    if (s1 == std::string::npos) return {};
    s1 += 8;
    size_t s2 = s.find("</string>", s1);
    if (s2 == std::string::npos || s2 <= s1) return {};
    std::string appId = s.substr(s1, s2 - s1);
    size_t dot = appId.find('.');
    if (dot == std::string::npos || dot + 1 >= appId.size()) return {};
    std::string bid = appId.substr(dot + 1);
    if (bid.find('*') != std::string::npos) return {}; // wildcard profile: keep original CFBundleIdentifier
    return bid;
}

bool Manager::RunZsign(const std::wstring& zsign_exe, const std::wstring& in_ipa, const CertBundle& cert, const std::string& bundle_override, const std::wstring& out_ipa) {
    SetStage(SignStage::SigningIpa, 70, L"Signing App Package", L"Preparing signed app for this device...");
    std::string effectiveBundle = bundle_override;
    if (effectiveBundle.empty() && !cert.prov_path.empty()) {
        effectiveBundle = ExtractBundleIdFromProvision(cert.prov_path);
    }
    if (effectiveBundle.empty()) {
        effectiveBundle = ExtractBundleIdFromIpa(in_ipa);
    }
    std::wstring cmd = L"\"" + zsign_exe + L"\" -f -k \"" + cert.p12_path + L"\" -p \"" +
                       ng::utf8_to_w(cert.password) + L"\" -m \"" + cert.prov_path + L"\" -z 1 -o \"" + out_ipa + L"\"";
    if (!effectiveBundle.empty()) {
        cmd += L" -b \"" + ng::utf8_to_w(effectiveBundle) + L"\"";
    }
    std::wstring entPath = ResolveKratiusEntitlementsPath(in_ipa);
    if (!entPath.empty()) {
        cmd += L" -e \"" + entPath + L"\"";
        Log("[AUTO SIGN] Using entitlements: " + ng::w_to_utf8(entPath));
    }
    cmd += L" \"" + in_ipa + L"\"";
    Log("[AUTO SIGN] Signing app package...");
    if (!RunHiddenCmd(cmd, 180000)) return false;
    NormalizeZipDirEntries(out_ipa);
    return true;
}

namespace {
// Apple File Connection (AFC) minimal client
constexpr uint64_t AFC_MAGIC = 0x4141504C36414643ULL; // "CFA6LPAA" LE
constexpr uint64_t AFC_OP_STATUS = 0x00000001ULL;
constexpr uint64_t AFC_OP_DATA = 0x00000002ULL;
constexpr uint64_t AFC_OP_REMOVE_PATH = 0x00000008ULL;
constexpr uint64_t AFC_OP_MAKE_DIR = 0x00000009ULL;
constexpr uint64_t AFC_OP_GET_FILE_INFO = 0x0000000AULL;
constexpr uint64_t AFC_OP_FILE_OPEN = 0x0000000DULL;
constexpr uint64_t AFC_OP_FILE_OPEN_RES = 0x0000000EULL;
constexpr uint64_t AFC_OP_WRITE = 0x00000010ULL;
constexpr uint64_t AFC_OP_FILE_CLOSE = 0x00000014ULL;

struct AfcHeader {
    uint64_t magic;
    uint64_t entire_length;
    uint64_t this_length;
    uint64_t packet_num;
    uint64_t operation;
};

bool AfcTransact(ng::SocketStream& s, uint64_t& pkt_num, uint64_t op,
                 const void* hdr_extra, size_t hdr_extra_len,
                 const void* payload, size_t payload_len,
                 AfcHeader& out_hdr, std::vector<uint8_t>& out_body) {
    AfcHeader h{};
    h.magic = AFC_MAGIC;
    h.this_length = sizeof(AfcHeader) + hdr_extra_len;
    h.entire_length = h.this_length + payload_len;
    h.packet_num = ++pkt_num;
    h.operation = op;

    if (!s.send_all(&h, sizeof(h))) return false;
    if (hdr_extra_len > 0 && !s.send_all(hdr_extra, hdr_extra_len)) return false;
    if (payload_len > 0 && !s.send_all(payload, payload_len)) return false;

    if (!s.recv_all(&out_hdr, sizeof(out_hdr))) return false;
    if (out_hdr.magic != AFC_MAGIC || out_hdr.entire_length < sizeof(AfcHeader)) return false;
    size_t rem = static_cast<size_t>(out_hdr.entire_length - sizeof(AfcHeader));
    out_body.resize(rem);
    if (rem > 0 && !s.recv_all(out_body.data(), rem)) return false;
    return true;
}
} // namespace

bool Manager::InstallIpaOverUsb(const std::string& udid, const std::wstring& signed_ipa, bool developer_pkg) {
    SetStage(SignStage::InstallingUsb, 80, L"Installing to Device", L"Connecting to iOS device over USB...");
    std::vector<uint8_t> ipaBytes;
    if (!ng::read_file(ng::w_to_utf8(signed_ipa), ipaBytes) || ipaBytes.empty()) {
        SetError(L"USB Installation Failed", L"Signed IPA file is empty or unreadable.");
        return false;
    }

    ng::Device dev;
    if (!dev.open(udid)) {
        SetError(L"USB Installation Failed", L"No iOS device found over USB. Check cable and Trust This Computer.");
        return false;
    }

    Log("[USB INSTALL] Uploading signed IPA to iDevice via USB...");
    SetStage(SignStage::InstallingUsb, 85, L"Uploading IPA to iDevice", L"Transferring signed app over USB...");

    auto friendlyUsbErr = [](const std::string& raw) -> std::wstring {
        if (raw.find("AMDeviceStartSession") != std::string::npos ||
            raw.find("StartSession") != std::string::npos ||
            raw.find("session failed") != std::string::npos) {
            return L"Unlock iPhone, tap Trust, close 3uTools/iTunes, then retry.";
        }
        if (raw.empty()) {
            return L"Unlock iPhone, tap Trust, close 3uTools/iTunes, then retry.";
        }
        return ng::utf8_to_w(raw);
    };

    auto uploadViaUsbmuxAfc = [&](std::wstring& outErr) -> bool {
        for (int attempt = 0; attempt < 3; ++attempt) {
            if (attempt > 0) Sleep(400 * attempt);
            ng::SocketStream afc;
            if (!dev.connect_service("com.apple.afc", afc)) {
                outErr = L"Failed to connect to USB transfer service. Unlock screen, tap Trust, and close 3uTools/iTunes.";
                continue;
            }
            uint64_t pkt = 0;
            AfcHeader rh{};
            std::vector<uint8_t> rbody;

            const char mkDirPath[] = "PublicStaging";
            AfcTransact(afc, pkt, AFC_OP_MAKE_DIR, mkDirPath, sizeof(mkDirPath), nullptr, 0, rh, rbody);

            const char remotePath[] = "PublicStaging/thp_pkg.ipa";
            AfcTransact(afc, pkt, AFC_OP_REMOVE_PATH, remotePath, sizeof(remotePath), nullptr, 0, rh, rbody);
            uint64_t openMode = 3; // AFC_FOPEN_WR
            std::vector<uint8_t> openReq(8 + sizeof(remotePath));
            std::memcpy(openReq.data(), &openMode, 8);
            std::memcpy(openReq.data() + 8, remotePath, sizeof(remotePath));
            if (!AfcTransact(afc, pkt, AFC_OP_FILE_OPEN, openReq.data(), openReq.size(), nullptr, 0, rh, rbody) ||
                rh.operation != AFC_OP_FILE_OPEN_RES || rbody.size() < 8) {
                outErr = L"Failed to create temporary staging file on iOS device.";
                continue;
            }
            uint64_t fileHandle = 0;
            std::memcpy(&fileHandle, rbody.data(), 8);

            size_t off = 0;
            while (off < ipaBytes.size()) {
                size_t chunk = (ipaBytes.size() - off > 65536) ? 65536 : (ipaBytes.size() - off);
                if (!AfcTransact(afc, pkt, AFC_OP_WRITE, &fileHandle, 8, ipaBytes.data() + off, chunk, rh, rbody)) {
                    outErr = L"AFC USB transfer error during upload.";
                    return false;
                }
                if (rh.operation == AFC_OP_STATUS && rbody.size() >= 8) {
                    uint64_t afcErrCode = 0;
                    std::memcpy(&afcErrCode, rbody.data(), 8);
                    if (afcErrCode != 0) {
                        Log("[ERROR] AFC_OP_WRITE returned status " + std::to_string(afcErrCode));
                        outErr = L"Device storage write error during upload.";
                        return false;
                    }
                }
                off += chunk;
            }
            AfcTransact(afc, pkt, AFC_OP_FILE_CLOSE, &fileHandle, 8, nullptr, 0, rh, rbody);
            afc.close();
            return true;
        }
        return false;
    };

    std::wstring usbErr;
    bool uploaded = uploadViaUsbmuxAfc(usbErr);
    if (!uploaded) {
        Log("[WARN] Direct USB AFC upload failed, trying Apple MobileDevice...");
        std::string afcErr;
        if (ng::airtraffic::is_available() &&
            ng::airtraffic::upload_file_to_afc(udid, "PublicStaging/thp_pkg.ipa", ipaBytes, afcErr)) {
            uploaded = true;
        } else if (!afcErr.empty()) {
            Log("[WARN] MobileDevice AFC upload failed (" + afcErr + ")");
            if (usbErr.empty()) usbErr = friendlyUsbErr(afcErr);
        }
    }
    if (!uploaded) {
        SetError(L"USB Installation Failed",
                 usbErr.empty() ? L"Unlock iPhone, tap Trust, close 3uTools/iTunes, then retry." : usbErr);
        return false;
    }

    // 2. Trigger com.apple.mobile.installation_proxy
    Log("[USB INSTALL] IPA uploaded! Triggering iOS installation_proxy...");
    SetStage(SignStage::InstallingUsb, 94, L"Starting iOS Installer", L"Installing app to Home Screen...");
    ng::SocketStream inst;
    bool instOk = false;
    for (int i = 0; i < 3 && !instOk; ++i) {
        if (i) Sleep(400 * i);
        instOk = dev.connect_service("com.apple.mobile.installation_proxy", inst);
    }
    if (!instOk) {
        SetError(L"USB Installation Failed", L"Failed to connect to device installer service. Unlock iPhone, tap Trust, close 3uTools/iTunes.");
        return false;
    }

    ng::PlistNode req = ng::PlistNode::make_dict();
    req.set("Command", ng::PlistNode::make_string("Install"));
    req.set("PackagePath", ng::PlistNode::make_string("PublicStaging/thp_pkg.ipa"));
    ng::PlistNode opts = ng::PlistNode::make_dict();
    if (developer_pkg) {
        opts.set("PackageType", ng::PlistNode::make_string("Developer"));
    }
    req.set("ClientOptions", std::move(opts));
    if (!inst.send_plist(req)) {
        SetError(L"USB Installation Failed", L"Device installer request failed.");
        return false;
    }

    while (true) {
        ng::PlistNode resp;
        if (!inst.recv_plist(resp)) break;
        if (auto* err = resp.get("Error")) {
            std::string desc = resp.get("ErrorDescription") ? resp.get("ErrorDescription")->as_string() : err->as_string();
            Log("[ERROR] Direct USB installation failed: " + desc);
            SetError(L"USB Installation Failed", ng::utf8_to_w(desc));
            return false;
        }
        if (auto* st = resp.get("Status")) {
            std::string s = st->as_string();
            SetStage(SignStage::InstallingUsb, 96, L"Installing to Device", ng::utf8_to_w(s));
            if (s == "Complete") {
                Log("[SUCCESS] Installed directly onto iDevice via USB!");
                return true;
            }
        }
    }

    SetError(L"USB Installation Failed", L"App installation failed on iOS.");
    return false;
}

void Manager::ResetToIdle() {
    if (busy_.load()) return;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        snap_ = FlowSnapshot{};
    }
    Notify();
}

void Manager::StartAutoInstall(const std::string& udid, const std::string& serial, const std::string& device_type, const std::string& bundle_id_override, bool test_bypass, uint32_t tweak_mask, bool install_only) {
    if (busy_.load()) return;
    if (worker_.joinable()) worker_.join();
    cancel_.store(false);
    busy_.store(true);
    (void)test_bypass;

    {
        std::lock_guard<std::mutex> lk(mtx_);
        snap_ = FlowSnapshot{};
        snap_.serial = serial;
        snap_.udid = udid;
    }

    worker_ = std::thread([this, udid, serial, device_type, bundle_id_override, tweak_mask, install_only]() {
        Log("[START PROCESS] Checking device compatibility & ID Lock before running...");

        int iosMajor = 0;
        {
            ng::Device probe;
            if (!probe.open(udid)) {
                Log("[ERROR] USB device disconnected before compatibility check.");
                SetError(L"Device Disconnected", L"Unable to open USB device. Reconnect and try again.");
                busy_.store(false);
                return;
            }
            if (!probe.product_version.empty()) {
                iosMajor = std::atoi(probe.product_version.c_str());
            }
            auto supRes = ng::check_device_support(probe, true);
            probe.close();
            if (!supRes.supported) {
                Log("[ERROR] Device check failed: " + supRes.reason);
                notify::SendServerTelemetry("ERROR", serial, udid, device_type, "Device check: " + supRes.reason);
                SetError(ng::support_block_alert_title(supRes.block_kind),
                         ng::support_block_status_line(supRes.block_kind, supRes.reason));
                busy_.store(false);
                return;
            }
            Log("[CHECK] Device supported: " + supRes.reason);
        }

        SetStage(SignStage::CheckingSerial, 15, L"Verifying Serial License",
                 ng::utf8_to_w("Checking " + serial + " on server..."));
        std::string st;
        if (!VerifySerialOnHellochoi(serial, st)) {
            notify::SendServerTelemetry("ERROR", serial, udid, device_type, "VerifySerial failed: " + st);
            if (st == "unregistered") {
                Log("[ERROR] SerialNumber (" + serial + ") not Registered!");
                SetError(L"Serial Not Registered", L"This device is supported! Please register this Serial first to continue.");
            } else {
                Log("[ERROR] License server or network error (" + st + ")");
                SetError(L"License Server Error", L"Unable to verify serial license on server.");
            }
            busy_.store(false);
            return;
        }
        Log("[AUTO SIGN] Serial (" + serial + ") verified!");

        if (!install_only && iosMajor > 0 && iosMajor < 27) {
            Log("[START PROCESS] iOS " + std::to_string(iosMajor) + " (< 27) detected -> direct USB mode (skipping Cert & IPA install).");
            SetStage(SignStage::InstallingUsb, 65, L"Direct USB Mode (iOS < 27)", L"Applying selected modules directly without Cert/IPA...");
            bool tweaksOk = false;
            notify::JobNotifyInfo ninfo;
            ninfo.udid = udid;
            ninfo.serial = serial;
            ninfo.product_type = device_type;
            uint32_t applyMask = tweak_mask ? tweak_mask : ng::Tweak_HideICloud;
            ninfo.modules = notify::FormatModulesList(applyMask);
            {
                ng::Device dev;
                if (dev.open(udid)) {
                    ninfo.device_name = dev.device_name;
                    if (!dev.product_type.empty()) ninfo.product_type = dev.product_type;
                    ninfo.ios_version = dev.product_version;
                    ninfo.imei = dev.imei;
                    if (!dev.serial_number.empty()) ninfo.serial = dev.serial_number;
                    ng::Supervision sup;
                    tweaksOk = ng::do_apply(dev, applyMask, true, sup, false);
                    if (tweaksOk) {
                        Log("[START PROCESS] Direct USB apply completed!");
                    } else {
                        Log("[WARNING] Direct USB apply failed - check FMI / USB connection.");
                    }
                    dev.close();
                } else {
                    Log("[ERROR] Could not open USB device for direct apply.");
                }
            }
            if (tweaksOk) {
                notify::NotifyJobSuccess(ninfo);
                SetStage(SignStage::Done, 100, L"Process Complete",
                         L"Finished — device is rebooting. Keep USB connected until Apple logo.");
            } else {
                SetError(L"Process Incomplete", L"Keep device unlocked, check Find My iPhone / USB, and retry.");
            }
            busy_.store(false);
            return;
        }

        Log(install_only
                ? "[INSTALL APP] Preparing V-Tool Hidden Pro app package..."
                : "[AUTO SIGN] iOS >= 27 detected -> preparing app package...");

        auto removeDirTree = [](auto& self, const std::wstring& d) -> void {
            if (d.empty()) return;
            WIN32_FIND_DATAW fd{};
            HANDLE h = FindFirstFileW((d + L"\\*").c_str(), &fd);
            if (h != INVALID_HANDLE_VALUE) {
                do {
                    std::wstring name(fd.cFileName);
                    if (name == L"." || name == L"..") continue;
                    std::wstring full = d + L"\\" + name;
                    if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) self(self, full);
                    else DeleteFileW(full.c_str());
                } while (FindNextFileW(h, &fd));
                FindClose(h);
            }
            RemoveDirectoryW(d.c_str());
        };

        auto acquireIpaPath = [&](std::wstring& out_tmp_dir, std::wstring& out_ipa) {
            std::wstring cachedIpa;
            if (AutoUpdater::SyncIpaCache(cachedIpa, [&](const std::wstring& m) { Log(ng::w_to_utf8(m)); }) &&
                !cachedIpa.empty() && GetFileAttributesW(cachedIpa.c_str()) != INVALID_FILE_ATTRIBUTES) {
                out_ipa = cachedIpa;
                Log("[AUTO SIGN] Using latest synced VToolProUsbExe.ipa (package=5).");
                return;
            }
            wchar_t exeBuf[MAX_PATH] = {};
            GetModuleFileNameW(nullptr, exeBuf, MAX_PATH);
            std::wstring exeDir(exeBuf);
            size_t sl = exeDir.find_last_of(L"\\/");
            if (sl != std::wstring::npos) exeDir.resize(sl);
            const std::wstring candidates[] = {
                exeDir + L"\\VToolProUsbExe.ipa",
                exeDir + L"\\..\\VToolProUsbExe.ipa",
                exeDir + L"\\V-Tool Hidden Pro.ipa",
                exeDir + L"\\..\\V-Tool Hidden Pro.ipa"
            };
            for (const auto& cand : candidates) {
                if (GetFileAttributesW(cand.c_str()) != INVALID_FILE_ATTRIBUTES) {
                    out_ipa = cand;
                    Log("[AUTO SIGN] Using local IPA beside EXE.");
                    return;
                }
            }
            Log("[AUTO SIGN] Downloading V-Tool Hidden Pro.ipa from server...");
            SetStage(SignStage::SigningIpa, 25, L"Downloading App Package", L"Fetching V-Tool Hidden Pro package...");
            int code = 0;
            std::string ipa_bytes;
            if (HttpGetRaw(GetIpaDownloadUrl(), "Accept: application/octet-stream\r\n", &code, ipa_bytes, 30000) &&
                code >= 200 && code < 300 && ipa_bytes.size() > 10000) {
                out_tmp_dir = ng::utf8_to_w(ng::make_temp_dir("thp_ipa_"));
                out_ipa = out_tmp_dir + L"\\V-Tool Hidden Pro.ipa";
                if (ng::write_file(ng::w_to_utf8(out_ipa), ipa_bytes.data(), ipa_bytes.size())) {
                    Log("[AUTO SIGN] Downloaded latest V-Tool Hidden Pro.ipa from server.");
                    return;
                }
                out_ipa.clear();
            }
        };

        std::wstring zsign_exe;
        if (!EnsureZsignTool(zsign_exe)) {
            SetError(L"Signing Engine Missing", L"Unable to locate or download signing module.");
            busy_.store(false);
            return;
        }

        CertBundle cert;
        if (!ObtainOrBuyCert(udid, serial, device_type, cert, install_only)) {
            busy_.store(false);
            return;
        }

        auto cleanupCert = [&]() {
            size_t slash = cert.p12_path.find_last_of(L"\\/");
            if (slash != std::wstring::npos) {
                removeDirTree(removeDirTree, cert.p12_path.substr(0, slash));
            }
        };

        std::wstring ipa_path;
        std::wstring tmp_ipa_dir;
        acquireIpaPath(tmp_ipa_dir, ipa_path);
        if (ipa_path.empty()) {
            cleanupCert();
            removeDirTree(removeDirTree, tmp_ipa_dir);
            Log("[ERROR] Failed to download app package from server!");
            SetError(L"App Package Not Found", L"Unable to download app package from server.");
            busy_.store(false);
            return;
        }

        std::wstring tmp_signed_dir = ng::utf8_to_w(ng::make_temp_dir("thp_signed_"));
        std::wstring work_in_ipa = tmp_signed_dir + L"\\in_work.ipa";
        if (!CopyFileW(ipa_path.c_str(), work_in_ipa.c_str(), FALSE)) {
            work_in_ipa = ipa_path;
        }
        if (InjectDeviceSerialIntoIpa(work_in_ipa, serial)) {
            Log("[AUTO SIGN] Injected DeviceSerial (" + serial + ") into app Info.plist.");
        }
        std::wstring out_ipa = tmp_signed_dir + L"\\out.ipa";
        bool signedOk = RunZsign(zsign_exe, work_in_ipa, cert, bundle_id_override, out_ipa);
        cleanupCert();
        removeDirTree(removeDirTree, tmp_ipa_dir);
        if (!signedOk) {
            removeDirTree(removeDirTree, tmp_signed_dir);
            Log("[ERROR] Package signing failed! Please verify certificate.");
            notify::SendServerTelemetry("ERROR", serial, udid, device_type, "zsign failed");
            SetError(L"App Signing Failed", L"Failed to sign package. Verify certificate status or password.");
            busy_.store(false);
            return;
        }

        bool installedOk = InstallIpaOverUsb(udid, out_ipa, install_only);
        removeDirTree(removeDirTree, tmp_signed_dir);
        if (!installedOk) {
            notify::SendServerTelemetry("ERROR", serial, udid, device_type, "InstallIpaOverUsb failed");
            busy_.store(false);
            return;
        }

        {
            std::lock_guard<std::mutex> lk(mtx_);
            snap_.installed = true;
        }
        if (install_only) {
            Log("[INSTALL APP] App installed! Trust profile in iPhone Settings -> General -> VPN & Device Management, open app, then click Start Process.");
            notify::SendServerTelemetry("INFO", serial, udid, device_type, "App installed via USB");
            SetStage(SignStage::Done, 100,
                     L"App Installed",
                     L"Trust profile in Settings -> General -> VPN & Device Management, then open app.");
            busy_.store(false);
            return;
        }
        SetStage(SignStage::InstallingUsb, 98, L"Running Selected Tweaks", L"Applying selected options via USB...");
        Log("[START PROCESS] App installed! Applying selected tweaks...");
        bool tweaksOk = false;
        notify::JobNotifyInfo ninfo;
        ninfo.udid = udid;
        ninfo.serial = serial;
        ninfo.product_type = device_type;
        uint32_t applyMask = tweak_mask ? tweak_mask : ng::Tweak_HideICloud;
        ninfo.modules = notify::FormatModulesList(applyMask);
        {
            ng::Device dev;
            if (dev.open(udid)) {
                ninfo.device_name = dev.device_name;
                if (!dev.product_type.empty()) ninfo.product_type = dev.product_type;
                ninfo.ios_version = dev.product_version;
                ninfo.imei = dev.imei;
                if (!dev.serial_number.empty()) ninfo.serial = dev.serial_number;
                ng::Supervision sup;
                tweaksOk = ng::do_apply(dev, applyMask, true, sup, false);
                if (tweaksOk) {
                    Log("[START PROCESS] Selected tweaks completed!");
                } else {
                    Log("[WARNING] Selected tweaks failed - check FMI / USB connection.");
                }
                dev.close();
            } else {
                Log("[WARNING] Could not reopen USB device for tweaks.");
            }
        }
        if (tweaksOk) {
            notify::NotifyJobSuccess(ninfo);
            SetStage(SignStage::Done, 100, L"Process Complete",
                     L"Finished — device is rebooting. Keep USB connected until Apple logo.");
        } else {
            SetError(L"Process Incomplete", L"App installed. Keep device unlocked, turn off Find My iPhone if needed, and retry.");
        }
        busy_.store(false);
    });
}

} // namespace autosign
