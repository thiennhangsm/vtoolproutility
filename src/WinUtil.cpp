#include "WinUtil.h"

#include <shlwapi.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>

#pragma comment(lib, "shlwapi.lib")

namespace WinUtil {

std::wstring Utf8ToWide(const std::string& utf8) {
    if (utf8.empty()) return {};
    const int len = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, out.data(), len);
    return out;
}

std::string WideToUtf8(const std::wstring& wide) {
    if (wide.empty()) return {};
    const int len = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(static_cast<size_t>(len - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, out.data(), len, nullptr, nullptr);
    return out;
}

std::wstring GetExeDirectory() {
    wchar_t buf[MAX_PATH]{};
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return L".";
    std::wstring path(buf, n);
    const auto pos = path.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return L".";
    return path.substr(0, pos);
}

bool IsAdministrator() {
    BOOL admin = FALSE;
    PSID administratorsGroup = nullptr;
    SID_IDENTIFIER_AUTHORITY ntAuthority = SECURITY_NT_AUTHORITY;
    if (AllocateAndInitializeSid(&ntAuthority, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0,
                                 &administratorsGroup)) {
        CheckTokenMembership(nullptr, administratorsGroup, &admin);
        FreeSid(administratorsGroup);
    }
    return admin == TRUE;
}

bool ElevateIfNeeded() {
    if (IsAdministrator()) return true;
    wchar_t exePath[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, exePath, MAX_PATH) == 0) return false;
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.lpVerb = L"runas";
    sei.lpFile = exePath;
    sei.lpDirectory = GetExeDirectory().c_str();
    sei.nShow = SW_SHOWDEFAULT;
    sei.fMask = SEE_MASK_NOASYNC;
    if (!ShellExecuteExW(&sei)) return false;
    return false;
}

void EnsureDirectory(const std::wstring& path) {
    std::error_code ec;
    std::filesystem::create_directories(path, ec);
}

bool FileExists(const std::wstring& path) { return std::filesystem::exists(path); }

bool DirectoryExists(const std::wstring& path) {
    std::error_code ec;
    return std::filesystem::is_directory(path, ec);
}

bool DeleteFileIfExists(const std::wstring& path) {
    std::error_code ec;
    return std::filesystem::remove(path, ec);
}

bool DeleteDirectoryRecursive(const std::wstring& path) {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
    return !ec;
}

std::wstring CombinePath(const std::wstring& a, const std::wstring& b) {
    wchar_t buf[MAX_PATH]{};
    if (PathCombineW(buf, a.c_str(), b.c_str())) return buf;
    if (a.empty()) return b;
    if (a.ends_with(L'\\') || a.ends_with(L'/')) return a + b;
    return a + L'\\' + b;
}

std::wstring GetFileName(const std::wstring& path) {
    const auto pos = path.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return path;
    return path.substr(pos + 1);
}

int64_t GetFileSize(const std::wstring& path) {
    std::error_code ec;
    const auto sz = std::filesystem::file_size(path, ec);
    return ec ? -1 : static_cast<int64_t>(sz);
}

std::wstring UrlEncodeFormValue(const std::wstring& value) {
    const std::string utf8 = WideToUtf8(value);
    std::wstring escaped;
    escaped.reserve(utf8.size() * 3);
    for (unsigned char c : utf8) {
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_' ||
            c == '.' || c == '~') {
            escaped += static_cast<wchar_t>(c);
        } else {
            wchar_t hex[8]{};
            swprintf_s(hex, L"%%%02X", c);
            escaped += hex;
        }
    }
    return escaped;
}

std::wstring Trim(const std::wstring& s) {
    size_t a = 0;
    while (a < s.size() && iswspace(s[a])) ++a;
    size_t b = s.size();
    while (b > a && iswspace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::wstring ToUpper(const std::wstring& s) {
    std::wstring out = s;
    std::transform(out.begin(), out.end(), out.begin(), [](wchar_t c) { return static_cast<wchar_t>(towupper(c)); });
    return out;
}

bool IEquals(const std::wstring& a, const std::wstring& b) {
    if (a.size() != b.size()) return false;
    return _wcsicmp(a.c_str(), b.c_str()) == 0;
}

std::vector<std::wstring> SplitLines(const std::wstring& text) {
    std::vector<std::wstring> lines;
    size_t i = 0;
    while (i < text.size()) {
        size_t j = text.find(L'\n', i);
        if (j == std::wstring::npos) j = text.size();
        std::wstring line = text.substr(i, j - i);
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        lines.push_back(line);
        i = j + 1;
    }
    return lines;
}

std::wstring ReadPipeToEnd(HANDLE pipe) {
    std::wstring result;
    wchar_t buf[4096];
    DWORD read = 0;
    for (;;) {
        if (!ReadFile(pipe, buf, sizeof(buf) - sizeof(wchar_t), &read, nullptr) || read == 0) break;
        const int chars = MultiByteToWideChar(CP_UTF8, 0, reinterpret_cast<char*>(buf), static_cast<int>(read), buf,
                                              static_cast<int>(sizeof(buf) / sizeof(wchar_t) - 1));
        if (chars > 0) {
            buf[chars] = L'\0';
            result += buf;
        }
    }
    return Trim(result);
}

} // namespace WinUtil