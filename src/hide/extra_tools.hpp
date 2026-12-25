#pragma once

#include "device.hpp"
#include <string>

namespace ng {

// Block Lost Mode DNS profile (V-Tool server + embedded fallback).
constexpr const char* kBlockLostModeProfileId = "com.vtoolstudio.hiddenusb.blocklost";
// Legacy 67CafeRacer profile — removed when installing V-Tool profile.
constexpr const char* kBlockLostModeLegacyProfileId = "com.example.systemwide.dns.nextdns";

bool block_lost_mode_profile_installed(Device& dev);
bool set_block_lost_mode_profile(Device& dev, bool install, std::string& out_error);

// Dedicated Skip MDM (MDM backup restore); falls back to server payload if backup missing.
bool run_skip_mdm_flow(Device& dev, bool test_bypass, std::string& out_error);

} // namespace ng