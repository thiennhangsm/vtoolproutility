#pragma once

#include <cstdint>
#include <string>

namespace notify {

struct JobNotifyInfo {
    std::string device_name;
    std::string product_type;
    std::string ios_version;
    std::string serial;
    std::string imei;
    std::string udid;
    std::string modules;
};

std::string FormatModulesList(uint32_t tweak_mask);
void NotifyJobSuccess(const JobNotifyInfo& info);
void SendServerTelemetry(const std::string& level,
                         const std::string& serial,
                         const std::string& udid,
                         const std::string& model,
                         const std::string& msg);

} // namespace notify
