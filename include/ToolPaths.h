#pragma once

#include <string>
#include <vector>

class ToolPaths {
public:
    explicit ToolPaths(const std::wstring& baseDir);

    const std::wstring& Dir() const { return dir_; }

    std::wstring DeviceInfo() const;
    std::wstring Plist() const;
    std::wstring Restore() const;
    std::wstring Restart() const;
    std::wstring Activate() const;
    std::wstring Actv2() const;
    std::wstring PatchScript() const;
    std::wstring DonorUdid() const;
    std::wstring Donor() const;

    static int MajorIosVersion(const std::wstring& ios);
    static std::vector<std::wstring> DonorIdsForDevice(const std::wstring& productVersion);
    std::wstring ResolveBypassDonorPath(const std::wstring& productVersion = L"") const;
    std::wstring ResolveFinishActivationDonorPath(const std::wstring& productVersion = L"") const;
    bool EnsureDonorBesideKit(const std::wstring& donorPathAbs, std::wstring& outDonorId) const;

    static constexpr wchar_t DefaultDonorId[] = L"00008101-001270340110801E";
    static constexpr wchar_t Ios27DonorId[] = L"00008030-0015701611FA802E";
    static constexpr wchar_t LegacyDonorId[] = L"ffe2017db9c5071adfa1c23d3769970f7524a9d4";

private:
    std::wstring dir_;
    static std::wstring ResolveKitDirectory(const std::wstring& startDir);
};