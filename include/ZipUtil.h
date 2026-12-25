#pragma once

#include <cstdint>
#include <string>
#include <vector>

bool ZipLooksUsable(const std::wstring& zipPath);
bool ZipLooksUsableBytes(const std::vector<uint8_t>& data);
bool ExtractZipToDirectory(const std::wstring& zipPath, const std::wstring& destDir);
bool ExtractZipFromMemory(const std::vector<uint8_t>& data, const std::wstring& destDir);