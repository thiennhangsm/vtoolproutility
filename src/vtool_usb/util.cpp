#include "util.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>

#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <random>

#pragma comment(lib, "bcrypt.lib")

namespace ng {

static std::mutex g_log_mtx;
static LogCallback g_log_cb;

void set_log_callback(LogCallback cb) {
    std::lock_guard<std::mutex> lk(g_log_mtx);
    g_log_cb = std::move(cb);
}

void log(const std::string& msg) {
    LogCallback cb;
    {
        std::lock_guard<std::mutex> lk(g_log_mtx);
        cb = g_log_cb;
    }
    if (cb) {
        cb(msg);
    } else {
        std::printf("%s\n", msg.c_str());
    }
}

std::string vformat(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    va_list ap2;
    va_copy(ap2, ap);
    int n = std::vsnprintf(nullptr, 0, fmt, ap);
    va_end(ap);
    if (n <= 0) {
        va_end(ap2);
        return {};
    }
    std::string out(static_cast<size_t>(n), '\0');
    std::vsnprintf(&out[0], static_cast<size_t>(n) + 1, fmt, ap2);
    va_end(ap2);
    return out;
}

void logf(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    va_list ap2;
    va_copy(ap2, ap);
    int n = std::vsnprintf(nullptr, 0, fmt, ap);
    va_end(ap);
    if (n <= 0) {
        va_end(ap2);
        return;
    }
    std::string out(static_cast<size_t>(n), '\0');
    std::vsnprintf(&out[0], static_cast<size_t>(n) + 1, fmt, ap2);
    va_end(ap2);
    log(out);
}

static std::string hash_hex(LPCWSTR alg, const void* data, size_t len) {
    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    if (BCryptOpenAlgorithmProvider(&hAlg, alg, nullptr, 0) != 0) return {};
    DWORD hashLen = 0, cbData = 0;
    BCryptGetProperty(hAlg, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hashLen), sizeof(hashLen), &cbData, 0);
    std::vector<uint8_t> digest(hashLen);
    if (BCryptCreateHash(hAlg, &hHash, nullptr, 0, nullptr, 0, 0) == 0) {
        if (len > 0) {
            BCryptHashData(hHash, const_cast<PUCHAR>(reinterpret_cast<const uint8_t*>(data)), static_cast<ULONG>(len), 0);
        }
        BCryptFinishHash(hHash, digest.data(), hashLen, 0);
        BCryptDestroyHash(hHash);
    }
    BCryptCloseAlgorithmProvider(hAlg, 0);

    static const char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(hashLen * 2);
    for (uint8_t b : digest) {
        out.push_back(kHex[(b >> 4) & 0xF]);
        out.push_back(kHex[b & 0xF]);
    }
    return out;
}

std::vector<uint8_t> sha1_raw(const void* data, size_t len) {
    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA1_ALGORITHM, nullptr, 0) != 0) return {};
    DWORD hashLen = 0, cbData = 0;
    BCryptGetProperty(hAlg, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hashLen), sizeof(hashLen), &cbData, 0);
    std::vector<uint8_t> digest(hashLen);
    if (BCryptCreateHash(hAlg, &hHash, nullptr, 0, nullptr, 0, 0) == 0) {
        if (len > 0) {
            BCryptHashData(hHash, const_cast<PUCHAR>(reinterpret_cast<const uint8_t*>(data)), static_cast<ULONG>(len), 0);
        }
        BCryptFinishHash(hHash, digest.data(), hashLen, 0);
        BCryptDestroyHash(hHash);
    }
    BCryptCloseAlgorithmProvider(hAlg, 0);
    return digest;
}

std::string sha1_hex(const void* data, size_t len) {
    return hash_hex(BCRYPT_SHA1_ALGORITHM, data, len);
}

std::string sha256_hex(const void* data, size_t len) {
    return hash_hex(BCRYPT_SHA256_ALGORITHM, data, len);
}

std::vector<uint8_t> base64_decode(const std::string& b64) {
    static const int T[256] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
        -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
        -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1
    };
    std::vector<uint8_t> out;
    int val = 0, valb = -8;
    for (unsigned char c : b64) {
        int d = T[c];
        if (d == -1) continue;
        val = (val << 6) + d;
        valb += 6;
        if (valb >= 0) {
            out.push_back(static_cast<uint8_t>((val >> valb) & 0xFF));
            valb -= 8;
        }
    }
    return out;
}

std::string base64_encode(const void* data, size_t len) {
    static const char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const uint8_t* p = reinterpret_cast<const uint8_t*>(data);
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        uint32_t b = (static_cast<uint32_t>(p[i]) << 16);
        if (i + 1 < len) b |= (static_cast<uint32_t>(p[i + 1]) << 8);
        if (i + 2 < len) b |= static_cast<uint32_t>(p[i + 2]);
        out.push_back(kB64[(b >> 18) & 0x3F]);
        out.push_back(kB64[(b >> 12) & 0x3F]);
        out.push_back((i + 1 < len) ? kB64[(b >> 6) & 0x3F] : '=');
        out.push_back((i + 2 < len) ? kB64[b & 0x3F] : '=');
    }
    return out;
}

std::wstring utf8_to_w(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), &w[0], n);
    return w;
}

std::string w_to_utf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), &s[0], n, nullptr, nullptr);
    return s;
}

bool write_file(const std::string& path, const void* data, size_t len) {
    std::wstring wp = utf8_to_w(path);
    HANDLE h = CreateFileW(wp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    const uint8_t* p = reinterpret_cast<const uint8_t*>(data);
    size_t rem = len;
    while (rem > 0) {
        DWORD chunk = static_cast<DWORD>(rem > 0x100000 ? 0x100000 : rem);
        DWORD written = 0;
        if (!WriteFile(h, p, chunk, &written, nullptr) || written == 0) {
            CloseHandle(h);
            return false;
        }
        p += written;
        rem -= written;
    }
    CloseHandle(h);
    return true;
}

bool read_file(const std::string& path, std::vector<uint8_t>& out) {
    out.clear();
    std::wstring wp = utf8_to_w(path);
    HANDLE h = CreateFileW(wp.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart < 0 || sz.QuadPart > 512LL * 1024 * 1024) {
        CloseHandle(h);
        return false;
    }
    out.resize(static_cast<size_t>(sz.QuadPart));
    size_t off = 0;
    while (off < out.size()) {
        DWORD chunk = static_cast<DWORD>((out.size() - off) > 0x100000 ? 0x100000 : (out.size() - off));
        DWORD rd = 0;
        if (!ReadFile(h, out.data() + off, chunk, &rd, nullptr) || rd == 0) {
            CloseHandle(h);
            out.clear();
            return false;
        }
        off += rd;
    }
    CloseHandle(h);
    return true;
}

bool file_exists(const std::string& path) {
    std::wstring wp = utf8_to_w(path);
    DWORD attr = GetFileAttributesW(wp.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

bool ensure_dir(const std::string& path) {
    if (path.empty()) return false;
    std::wstring wp = utf8_to_w(path);
    DWORD attr = GetFileAttributesW(wp.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) return true;

    std::wstring cur;
    for (size_t i = 0; i < wp.size(); ++i) {
        wchar_t c = wp[i];
        cur.push_back(c);
        if (c == L'\\' || c == L'/' || i + 1 == wp.size()) {
            if (cur.size() >= 2 && cur.back() != L':') {
                CreateDirectoryW(cur.c_str(), nullptr);
            }
        }
    }
    attr = GetFileAttributesW(wp.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
}

std::string path_join(const std::string& a, const std::string& b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    char last = a.back();
    if (last == '\\' || last == '/') return a + b;
    return a + "\\" + b;
}

std::string make_temp_dir(const std::string& prefix) {
    wchar_t tmp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, tmp);
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_int_distribution<uint32_t> dist(0, 0xFFFFFFFFu);
    std::string dir = path_join(w_to_utf8(tmp), prefix + vformat("%08x", dist(gen)));
    ensure_dir(dir);
    return dir;
}

} // namespace ng
