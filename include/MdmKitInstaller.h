#pragma once

#include <functional>
#include <future>
#include <mutex>
#include <string>

class MdmKitInstaller {
public:
    using ProgressFn = std::function<void(int percent, const std::wstring& message)>;
    using LogFn = std::function<void(const std::wstring& message)>;

    static bool KitLooksReady(const std::wstring& kitDir);
    static std::future<bool> EnsureKitAsync(const std::wstring& kitDir, ProgressFn progress, LogFn log);
    static bool EnsureKit(const std::wstring& kitDir, ProgressFn progress, LogFn log);

    static const wchar_t* const KitUrls[];
    static const size_t KitUrlCount;
};