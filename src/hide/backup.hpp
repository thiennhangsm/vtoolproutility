#pragma once

#include "plist_mini.hpp"
#include "tweaks.hpp"
#include <string>
#include <vector>

namespace ng {

struct DeviceInfoForBackup {
    std::string udid;
    std::string serial_number;
    std::string device_name;
    std::string product_type;
    std::string product_version;
    std::string build_version;
    std::string imei;
    std::string keybag_b64;
    PlistNode lockdown_plist;
};

bool write_backup(const std::vector<TweakFile>& files,
                  const std::string& backup_root,
                  const DeviceInfoForBackup& dev,
                  std::string& out_backup_dir);

} // namespace ng
