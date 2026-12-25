#pragma once

#include "device.hpp"
#include "tweaks.hpp"
#include <string>

namespace ng {

enum class ApplyIosMode {
    AutoDetect = 0,
    DirectUsb = 1,   // iOS 18–26: backup/USB, no IPA app
    AppPayload = 2   // iOS 27: VTool USB app payloads
};

bool wait_for_device(const std::string& udid, int timeout_sec);
bool do_check(Device& dev);
bool do_build(Device& dev, uint32_t flags, const Supervision& sup, const std::string& out_root, bool test_bypass = false);
bool do_apply(Device& dev, uint32_t flags, bool reboot, const Supervision& sup, bool test_bypass = false,
              const std::string& tmp_root = {}, bool use_cafe_skip_mdm = true,
              ApplyIosMode ios_mode = ApplyIosMode::AutoDetect);

} // namespace ng
