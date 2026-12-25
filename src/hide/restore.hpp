#pragma once

#include "device.hpp"
#include <string>

namespace ng {

bool perform_restore(Device& dev, const std::string& backup_root, bool reboot, int* out_err = nullptr);

} // namespace ng
