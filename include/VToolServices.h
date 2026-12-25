#pragma once

#include "DeviceSnapshot.h"

#include <string>

namespace VToolApp {
inline constexpr wchar_t Version[] = L"4.0";
inline constexpr wchar_t ProductName[] = L"V-Tool Pro Utility V4.0";
inline constexpr wchar_t DisplayName[] = L"V-Tool Pro Utility V4.0";
inline constexpr wchar_t Subtitle[] = L"iOS USB Device Management Suite";
inline constexpr wchar_t ServiceId[] = L"704";
inline constexpr wchar_t UserAgent[] = L"V-Tool Pro Windows";
inline constexpr wchar_t TelegramPlatform[] = L"V-Tool MDM Bypass by USB";
} // namespace VToolApp

enum class SerialCheckOutcome { Authorized, NotRegistered, AuthFailed, NetworkError };

namespace SerialAuth {
inline constexpr wchar_t CheckUrl[] = L"https://auto-dns-hacmac.jonson-server.workers.dev/v1/c?service=704&serial=";
SerialCheckOutcome Check(const std::wstring& serial);
bool IsAuthorized(const std::wstring& body);
} // namespace SerialAuth

namespace TelegramNotify {
inline constexpr wchar_t NotifyUrl[] = L"https://auto-dns-hacmac.jonson-server.workers.dev/v1/mdm-usb/notify";
void NotifyMdmSuccess(const DeviceSnapshot& snap);
} // namespace TelegramNotify
