#pragma once

#include <string>

namespace Tool {
std::wstring Run(const std::wstring& exe, const std::wstring& args, int timeoutMs = 15000,
                 const std::wstring* cwd = nullptr);
} // namespace Tool