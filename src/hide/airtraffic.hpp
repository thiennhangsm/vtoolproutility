#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ng {
namespace airtraffic {

struct DeployResult {
    bool ok = false;
    bool stage_succeeded = false;
    bool air_traffic_succeeded = false;
    bool exact_bytes_recovered = false;
    bool cleanup_complete = false;
    std::string error_message;
};

bool is_available();

bool upload_file_to_afc(
    const std::string& udid,
    const std::string& remote_path,
    const std::vector<uint8_t>& data,
    std::string& out_error
);

DeployResult deploy_payload(
    const std::string& udid,
    const std::string& target_dir,
    const std::string& leaf_name,
    const std::vector<uint8_t>& payload,
    bool strict_account_finish = false,
    bool unlink_existing_only = false
);

} // namespace airtraffic
} // namespace ng
