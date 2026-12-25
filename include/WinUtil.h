#pragma once

#include <string>
#include <vector>
#include <windows.h>

namespace WinUtil {
std::wstring Utf8ToWide(const std::string& utf8);
std::string WideToUtf8(const std::wstring& wide);
std::wstring GetExeDirectory();
bool IsAdministrator();
bool ElevateIfNeeded();
void EnsureDirectory(const std::wstring& path);
bool FileExists(const std::wstring& path);
bool DirectoryExists(const std::wstring& path);
bool DeleteFileIfExists(const std::wstring& path);
bool DeleteDirectoryRecursive(const std::wstring& path);
std::wstring CombinePath(const std::wstring& a, const std::wstring& b);
std::wstring GetFileName(const std::wstring& path);
int64_t GetFileSize(const std::wstring& path);
std::wstring UrlEncodeFormValue(const std::wstring& value);
std::wstring Trim(const std::wstring& s);
std::wstring ToUpper(const std::wstring& s);
bool IEquals(const std::wstring& a, const std::wstring& b);
std::vector<std::wstring> SplitLines(const std::wstring& text);
std::wstring ReadPipeToEnd(HANDLE pipe);
} // namespace WinUtil