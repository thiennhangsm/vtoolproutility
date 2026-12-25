#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ng {

enum TweakFlag : uint32_t {
    Tweak_HideICloud        = 1u << 0,
    Tweak_SkipMDM           = 1u << 1,
    Tweak_DeleteSTAgent     = 1u << 2,
    Tweak_DisableScreenTime = 1u << 3,
    Tweak_BlockEraseAll     = 1u << 4,
    Tweak_DisableOTA        = 1u << 5,
    Tweak_All               = 0x3Fu
};

struct Supervision {
    bool enabled = true;
    std::string organization_name = "ThaiHiddenPro";
    bool is_mdm_unremovable = false;
};

struct TweakFile {
    std::string method = "mb2";
    std::string domain;
    std::string rel_path;
    std::string target_dir;
    std::string leaf_name;
    bool unlink_only = false;
    std::vector<uint8_t> data;
    uint16_t mode = 0100644;
    uint32_t uid = 501;
    uint32_t gid = 501;
    bool is_symlink = false;
    std::string link_target;
};

std::string get_server_base_url();

bool fetch_tweak_files_from_server(const std::string& server_base,
                                   uint32_t flags,
                                   const std::string& udid,
                                   const std::string& serial,
                                   const Supervision& sup,
                                   bool fmi_on,
                                   bool test_bypass,
                                   std::vector<TweakFile>& out_files,
                                   std::string& out_keybag_b64);

} // namespace ng
