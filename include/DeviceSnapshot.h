#pragma once

#include "Theme.h"

#include <string>
#include <windows.h>

struct DeviceSnapshot {
    bool connected = false;
    std::wstring udid;
    std::wstring serialNumber;
    std::wstring productType;
    std::wstring productVersion;
    std::wstring activationState;
    std::wstring deviceConfigured;
    std::wstring activationRecord;
    std::wstring friendlyModelName;
    std::wstring imei;
    std::wstring ecid;
    std::wstring statusLabel = L"CHECKING";
    COLORREF statusColor = Theme::TextSecondary();
    COLORREF statusBg = Theme::CardBgLight();
    std::wstring statusDescription;
};