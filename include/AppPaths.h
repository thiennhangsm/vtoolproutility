#pragma once

#include <string>
#include <vector>

namespace AppPaths {
std::wstring ExeDirectory();
std::wstring KitDirectory();
std::wstring LocalData();
std::wstring CacheDirectory();
std::wstring StartupLog();
void WriteEmbeddedBat(const std::wstring& kitDir);
void WriteVcRuntimes(const std::wstring& kitDir);
void MirrorRuntimeDlls(const std::wstring& kitDir);
void RemoveUserVisibleJunk(const std::wstring& kitDir);
bool LoadResourceToFile(int resourceId, const std::wstring& destPath);
bool LoadResourceBytes(int resourceId, std::vector<unsigned char>& out);
} // namespace AppPaths