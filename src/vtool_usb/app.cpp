#include "app.hpp"
#include "airtraffic.hpp"
#include "backup.hpp"
#include "extra_tools.hpp"
#include "obf.hpp"
#include "restore.hpp"
#include "util.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstdlib>
#include <cstring>

namespace ng {

namespace {
constexpr uint64_t HA_AFC_MAGIC = 0x4141504C36414643ULL; // "CFA6LPAA" LE
constexpr uint64_t HA_AFC_OP_STATUS = 0x00000001ULL;
constexpr uint64_t HA_AFC_OP_DATA = 0x00000002ULL;
constexpr uint64_t HA_AFC_OP_READ_DIR = 0x00000003ULL;
constexpr uint64_t HA_AFC_OP_REMOVE_PATH = 0x00000008ULL;
constexpr uint64_t HA_AFC_OP_MAKE_DIR = 0x00000009ULL;
constexpr uint64_t HA_AFC_OP_FILE_OPEN = 0x0000000DULL;
constexpr uint64_t HA_AFC_OP_FILE_OPEN_RES = 0x0000000EULL;
constexpr uint64_t HA_AFC_OP_READ = 0x0000000FULL;
constexpr uint64_t HA_AFC_OP_WRITE = 0x00000010ULL;
constexpr uint64_t HA_AFC_OP_FILE_CLOSE = 0x00000014ULL;

struct HaAfcHeader {
    uint64_t magic;
    uint64_t entire_length;
    uint64_t this_length;
    uint64_t packet_num;
    uint64_t operation;
};

bool ha_afc_transact(SocketStream& s, uint64_t& pkt_num, uint64_t op,
                     const void* hdr_extra, size_t hdr_extra_len,
                     const void* payload, size_t payload_len,
                     HaAfcHeader& out_hdr, std::vector<uint8_t>& out_body) {
    HaAfcHeader h{};
    h.magic = HA_AFC_MAGIC;
    h.this_length = sizeof(HaAfcHeader) + hdr_extra_len;
    h.entire_length = h.this_length + payload_len;
    h.packet_num = ++pkt_num;
    h.operation = op;

    std::vector<uint8_t> pktBuf;
    pktBuf.reserve(sizeof(h) + hdr_extra_len + payload_len);
    const uint8_t* hb = reinterpret_cast<const uint8_t*>(&h);
    pktBuf.insert(pktBuf.end(), hb, hb + sizeof(h));
    if (hdr_extra_len > 0) {
        const uint8_t* eb = reinterpret_cast<const uint8_t*>(hdr_extra);
        pktBuf.insert(pktBuf.end(), eb, eb + hdr_extra_len);
    }
    if (payload_len > 0) {
        const uint8_t* pb = reinterpret_cast<const uint8_t*>(payload);
        pktBuf.insert(pktBuf.end(), pb, pb + payload_len);
    }
    if (!s.send_all(pktBuf.data(), pktBuf.size())) return false;

    if (!s.recv_all(&out_hdr, sizeof(out_hdr))) return false;
    if (out_hdr.magic != HA_AFC_MAGIC || out_hdr.entire_length < sizeof(HaAfcHeader)) return false;
    size_t rem = static_cast<size_t>(out_hdr.entire_length - sizeof(HaAfcHeader));
    out_body.resize(rem);
    if (rem > 0 && !s.recv_all(out_body.data(), rem)) return false;
    return true;
}

bool ha_afc_write_file(SocketStream& afc, uint64_t& pkt, const std::string& remote_path, const uint8_t* data, size_t len) {
    HaAfcHeader rh{};
    std::vector<uint8_t> rbody;
    ha_afc_transact(afc, pkt, HA_AFC_OP_REMOVE_PATH, remote_path.c_str(), remote_path.size() + 1, nullptr, 0, rh, rbody);

    for (uint64_t openMode : {3ULL, 2ULL, 4ULL}) {
        std::vector<uint8_t> openReq(8 + remote_path.size() + 1);
        std::memcpy(openReq.data(), &openMode, 8);
        std::memcpy(openReq.data() + 8, remote_path.c_str(), remote_path.size() + 1);
        if (!ha_afc_transact(afc, pkt, HA_AFC_OP_FILE_OPEN, openReq.data(), openReq.size(), nullptr, 0, rh, rbody)) {
            logf("[afc] open(%s, mode=%llu) transact failed", remote_path.c_str(), openMode);
            return false;
        }
        if (rh.operation == HA_AFC_OP_FILE_OPEN_RES && rbody.size() >= 8) {
            uint64_t fileHandle = 0;
            std::memcpy(&fileHandle, rbody.data(), 8);
            logf("[afc] open(%s, mode=%llu) handle=%llu", remote_path.c_str(), openMode, fileHandle);
            size_t off = 0;
            bool wok = true;
            while (off < len) {
                size_t chunk = (len - off > 65536) ? 65536 : (len - off);
                if (!ha_afc_transact(afc, pkt, HA_AFC_OP_WRITE, &fileHandle, 8, data + off, chunk, rh, rbody)) {
                    wok = false;
                    break;
                }
                if (rh.operation == HA_AFC_OP_STATUS && rbody.size() >= 8) {
                    uint64_t afcErr = 0;
                    std::memcpy(&afcErr, rbody.data(), 8);
                    if (afcErr != 0) {
                        logf("[afc] write(%s) status=%llu", remote_path.c_str(), afcErr);
                        wok = false;
                        break;
                    }
                }
                off += chunk;
            }
            ha_afc_transact(afc, pkt, HA_AFC_OP_FILE_CLOSE, &fileHandle, 8, nullptr, 0, rh, rbody);
            return wok;
        } else {
            uint64_t st = (rbody.size() >= 8) ? *reinterpret_cast<const uint64_t*>(rbody.data()) : 0;
            logf("[afc] open(%s, mode=%llu) op=%llu st=%llu", remote_path.c_str(), openMode, rh.operation, st);
        }
    }
    return false;
}

std::vector<std::string> find_vtool_app_bundle_ids(Device& dev) {
    std::vector<std::string> results;
    SocketStream inst;
    if (!dev.connect_service("com.apple.mobile.installation_proxy", inst)) {
        log("[!] Failed to connect to installation_proxy.");
        return results;
    }
    PlistNode attrs = PlistNode::make_array();
    attrs.arr_val.push_back(PlistNode::make_string("CFBundleIdentifier"));
    attrs.arr_val.push_back(PlistNode::make_string("CFBundleDisplayName"));
    attrs.arr_val.push_back(PlistNode::make_string("CFBundleExecutable"));

    PlistNode opts = PlistNode::make_dict();
    opts.set("ApplicationType", PlistNode::make_string("User"));
    opts.set("ReturnAttributes", attrs);
    PlistNode req = PlistNode::make_dict();
    req.set("Command", PlistNode::make_string("Lookup"));
    req.set("ClientOptions", opts);
    if (!inst.send_plist(req)) {
        log("[!] installation_proxy send_plist failed.");
        return results;
    }

    PlistNode resp;
    if (!inst.recv_plist(resp)) {
        log("[!] installation_proxy recv_plist failed.");
        return results;
    }
    auto* lookup = resp.get("LookupResult");
    if (!lookup || !lookup->is_dict()) {
        log("[!] installation_proxy LookupResult missing.");
        return results;
    }

    auto addUnique = [&](const std::string& bid) {
        if (bid.empty()) return;
        for (const auto& existing : results) {
            if (existing == bid) return;
        }
        results.push_back(bid);
    };

    // Priority 1: newest VTool USB builds (com.vtool.* prefix or DisplayName "VTool USB")
    for (const auto& kv : lookup->dict_val) {
        auto* disp = kv.second.get("CFBundleDisplayName");
        if (kv.first.rfind("com.vtool.", 0) == 0 ||
            (disp && disp->as_string() == "VTool USB")) {
            addUnique(kv.first);
        }
    }

    // Priority 2: any app whose executable is VToolProc / KratiusProc or display name is V-Tool Hidden Pro
    for (const auto& kv : lookup->dict_val) {
        auto* exe = kv.second.get("CFBundleExecutable");
        auto* disp = kv.second.get("CFBundleDisplayName");
        if ((exe && (exe->as_string() == "VToolProc" || exe->as_string() == "KratiusProc")) ||
            (disp && (disp->as_string() == "V-Tool Hidden Pro" || disp->as_string() == "E Hidden"))) {
            addUnique(kv.first);
        }
    }

    // Priority 3: legacy known bundle IDs
    const std::string known[] = {
        OBF("com.kratius.kratiusproc"),
        OBF("com.vtool.hiddenpro.app"),
        OBF("com.vtool.ios.selfhost"),
        OBF("app.purple5627.alfalfa4117"),
        OBF("com.thaigsmpro.thaihiddenpro"),
        OBF("com.tuanem.test.iostest")
    };
    for (const auto& bid : known) {
        if (lookup->get(bid) != nullptr) addUnique(bid);
    }

    if (results.empty()) {
        log("[!] No VTool USB bundle ID found in LookupResult.");
    }
    return results;
}

bool push_payloads_to_single_app(Device& dev, const std::string& bundleId, const std::vector<TweakFile>& files, uint32_t flags, bool reboot) {
    log("[i] Pushing USB payloads to " + bundleId + " (/Documents)...");
    SocketStream ha;
    bool vendOk = false;
    for (const char* cmdName : {"VendContainer", "VendDocuments"}) {
        ha.close();
        if (!dev.connect_service("com.apple.mobile.house_arrest", ha)) {
            log("[!] Failed to connect to house_arrest service.");
            return false;
        }
        PlistNode req = PlistNode::make_dict();
        req.set("Command", PlistNode::make_string(cmdName));
        req.set("Identifier", PlistNode::make_string(bundleId));
        if (!ha.send_plist(req)) continue;

        PlistNode resp;
        if (!ha.recv_plist(resp)) continue;
        if (auto* err = resp.get("Error")) {
            log(std::string("[!] house_arrest ") + cmdName + " error: " + err->as_string());
            continue;
        }
        vendOk = true;
        break;
    }
    if (!vendOk) return false;

    uint64_t pkt = 0;
    HaAfcHeader rh{};
    std::vector<uint8_t> rbody;
    const std::string payloadsDir = "/Documents/Payloads";
    ha_afc_transact(ha, pkt, HA_AFC_OP_MAKE_DIR, payloadsDir.c_str(), payloadsDir.size() + 1, nullptr, 0, rh, rbody);

    size_t pushed = 0;
    bool hasPurpleBuddy = false;
    for (const auto& tf : files) {
        if (tf.unlink_only || tf.data.empty()) continue;
        std::string name = tf.leaf_name;
        if (name.empty() && !tf.rel_path.empty()) {
            size_t sl = tf.rel_path.find_last_of('/');
            name = (sl == std::string::npos) ? tf.rel_path : tf.rel_path.substr(sl + 1);
        }
        if (name.empty()) continue;
        if (name == "com.apple.purplebuddy.plist") hasPurpleBuddy = true;
        std::string remote = "/Documents/" + name;
        if (ha_afc_write_file(ha, pkt, remote, tf.data.data(), tf.data.size())) {
            logf("[usb] pushed %s (%zu bytes)", remote.c_str(), tf.data.size());
            ++pushed;
        } else {
            log("[!] failed to push " + remote);
        }
    }

    if (!hasPurpleBuddy && (flags & (Tweak_DisableScreenTime | Tweak_DeleteSTAgent)) != 0) {
        const std::string partialBuddy =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
            "<plist version=\"1.0\">\n<dict>\n"
            "\t<key>SetupDone</key>\n\t<false/>\n"
            "\t<key>SetupFinishedAllSteps</key>\n\t<false/>\n"
            "\t<key>UserChoseLanguage</key>\n\t<true/>\n"
            "\t<key>SetupState</key>\n\t<string>SetupUsingAssistant</string>\n"
            "\t<key>ScreenTimePresented</key>\n\t<false/>\n"
            "\t<key>setupMigratorVersion</key>\n\t<integer>10</integer>\n"
            "\t<key>SetupVersion</key>\n\t<integer>11</integer>\n"
            "</dict>\n</plist>\n";
        if (ha_afc_write_file(ha, pkt, "/Documents/com.apple.purplebuddy.plist",
                              reinterpret_cast<const uint8_t*>(partialBuddy.data()), partialBuddy.size())) {
            log("[usb] pushed /Documents/com.apple.purplebuddy.plist (partial setup)");
            ++pushed;
        }
    }

    const std::string staleResult = "/Documents/usb_result.json";
    ha_afc_transact(ha, pkt, HA_AFC_OP_REMOVE_PATH, staleResult.c_str(), staleResult.size() + 1, nullptr, 0, rh, rbody);

    std::string cmdJson = "{\"action\":\"force_fmi\",\"mask\":" + std::to_string(flags) +
                          ",\"serial\":\"" + dev.serial_number +
                          "\",\"reboot\":" + (reboot ? "true" : "false") + "}";
    if (!ha_afc_write_file(ha, pkt, "/Documents/usb_command.json",
                           reinterpret_cast<const uint8_t*>(cmdJson.data()), cmdJson.size())) {
        log("[!] failed to write /Documents/usb_command.json");
        return false;
    }
    logf("[i] Pushed %zu payload(s) + usb_command.json to %s (/Documents).", pushed, bundleId.c_str());
    ha.close();
    return true;
}

bool push_payloads_to_app_documents(Device& dev, const std::vector<std::string>& bundleIds, const std::vector<TweakFile>& files, uint32_t flags, bool reboot, std::vector<std::string>& out_pushed_ids) {
    out_pushed_ids.clear();
    if (bundleIds.empty()) {
        log("[!] VTool USB app not found on device. Click 'Install App' first.");
        return false;
    }
    for (const auto& bid : bundleIds) {
        if (push_payloads_to_single_app(dev, bid, files, flags, reboot)) {
            out_pushed_ids.push_back(bid);
        }
    }
    return !out_pushed_ids.empty();
}
} // namespace

bool ha_afc_read_file(SocketStream& afc, uint64_t& pkt, const std::string& remote_path, std::string& out_data) {
    out_data.clear();
    HaAfcHeader rh{};
    std::vector<uint8_t> rbody;
    uint64_t openMode = 1ULL; // O_RDONLY
    std::vector<uint8_t> openReq(8 + remote_path.size() + 1);
    std::memcpy(openReq.data(), &openMode, 8);
    std::memcpy(openReq.data() + 8, remote_path.c_str(), remote_path.size() + 1);
    if (!ha_afc_transact(afc, pkt, HA_AFC_OP_FILE_OPEN, openReq.data(), openReq.size(), nullptr, 0, rh, rbody)) {
        return false;
    }
    if (rh.operation != HA_AFC_OP_FILE_OPEN_RES || rbody.size() < 8) {
        return false;
    }
    uint64_t fileHandle = 0;
    std::memcpy(&fileHandle, rbody.data(), 8);
    struct { uint64_t handle; uint64_t max_len; } readReq{ fileHandle, 8192ULL };
    if (ha_afc_transact(afc, pkt, HA_AFC_OP_READ, &readReq, sizeof(readReq), nullptr, 0, rh, rbody) &&
        rh.operation == HA_AFC_OP_DATA && !rbody.empty()) {
        out_data.assign(reinterpret_cast<const char*>(rbody.data()), rbody.size());
    }
    ha_afc_transact(afc, pkt, HA_AFC_OP_FILE_CLOSE, &fileHandle, 8, nullptr, 0, rh, rbody);
    return !out_data.empty();
}

bool wait_for_usb_result(Device& dev, const std::vector<std::string>& bundleIds, int timeout_sec, bool& out_ok, std::string& out_msg) {
    out_ok = false;
    out_msg.clear();
    if (bundleIds.empty()) return false;
    for (int i = 0; i < timeout_sec; ++i) {
        for (const auto& bundleId : bundleIds) {
            SocketStream ha;
            for (const char* cmdName : {"VendContainer", "VendDocuments"}) {
                ha.close();
                if (!dev.connect_service("com.apple.mobile.house_arrest", ha)) break;
                PlistNode req = PlistNode::make_dict();
                req.set("Command", PlistNode::make_string(cmdName));
                req.set("Identifier", PlistNode::make_string(bundleId));
                if (!ha.send_plist(req)) continue;
                PlistNode resp;
                if (!ha.recv_plist(resp) || resp.get("Error")) continue;
                uint64_t pkt = 0;
                std::string json;
                if (ha_afc_read_file(ha, pkt, "/Documents/usb_result.json", json)) {
                    out_ok = (json.find("\"ok\" : true") != std::string::npos || json.find("\"ok\":true") != std::string::npos);
                    size_t mpos = json.find("\"message\"");
                    if (mpos != std::string::npos) {
                        size_t q1 = json.find('"', mpos + 9);
                        if (q1 != std::string::npos) {
                            size_t q2 = json.find('"', q1 + 1);
                            if (q2 != std::string::npos) out_msg = json.substr(q1 + 1, q2 - q1 - 1);
                        }
                    }
                    ha.close();
                    // Clean up unused usb_command.json from any other duplicate VTool app
                    for (const auto& otherId : bundleIds) {
                        if (otherId == bundleId) continue;
                        SocketStream haClean;
                        if (dev.connect_service("com.apple.mobile.house_arrest", haClean)) {
                            PlistNode creq = PlistNode::make_dict();
                            creq.set("Command", PlistNode::make_string("VendContainer"));
                            creq.set("Identifier", PlistNode::make_string(otherId));
                            PlistNode cresp;
                            if (haClean.send_plist(creq) && haClean.recv_plist(cresp) && !cresp.get("Error")) {
                                uint64_t cpkt = 0;
                                HaAfcHeader crh{};
                                std::vector<uint8_t> crb;
                                const std::string staleCmd = "/Documents/usb_command.json";
                                ha_afc_transact(haClean, cpkt, HA_AFC_OP_REMOVE_PATH, staleCmd.c_str(), staleCmd.size() + 1, nullptr, 0, crh, crb);
                            }
                            haClean.close();
                        }
                    }
                    return true;
                }
                break;
            }
        }
        log("[usb-wait] Applying configuration on iPhone...");
        Sleep(1000);
    }
    return false;
}

bool wait_for_device(const std::string& udid, int timeout_sec) {
    int waited = 0;
    while (waited < timeout_sec) {
        Device d;
        if (d.open(udid)) {
            d.close();
            return true;
        }
        Sleep(1000);
        ++waited;
    }
    return false;
}

bool do_check(Device& dev) {
    log("[i] udid: " + dev.udid);
    PlistNode cc;
    if (!get_cloud_config(dev, cc)) {
        log("[!] Unable to read cloud config (MCInstall)");
        return false;
    }
    bool sup = cc.get("IsSupervised") ? cc.get("IsSupervised")->as_bool() : false;
    std::string org = cc.get("OrganizationName") ? cc.get("OrganizationName")->as_string() : "";
    auto* certs = cc.get("SupervisorHostCertificates");
    int certCount = (certs && certs->is_array()) ? static_cast<int>(certs->arr_val.size()) : 0;
    if (sup) {
        logf("[i] VERIFY OK: IsSupervised = true, OrganizationName = %s, supervisor certs = %d",
             org.c_str(), certCount);
    } else {
        log("[i] Cloud has not yet been applied / IsSupervised = false");
    }
    return true;
}

bool do_build(Device& dev, uint32_t flags, const Supervision& sup, const std::string& out_root, bool test_bypass) {
    if (flags == 0) {
        log("[!] no tweak selected");
        return false;
    }

    std::vector<TweakFile> files;
    std::string keybag_b64;
    if (!fetch_tweak_files_from_server(get_server_base_url(), flags, dev.udid, dev.serial_number, sup, dev.fmip_associated, test_bypass, files, keybag_b64)) {
        return false;
    }

    DeviceInfoForBackup info;
    info.udid = dev.udid;
    info.serial_number = dev.serial_number;
    info.device_name = dev.device_name;
    info.product_type = dev.product_type;
    info.product_version = dev.product_version;
    info.build_version = dev.build_version;
    info.imei = dev.imei;
    info.keybag_b64 = std::move(keybag_b64);

    std::string backup_dir;
    if (!write_backup(files, out_root, info, backup_dir)) {
        log("[!] backup creation failed");
        return false;
    }
    return true;
}

static void remove_dir_recursive(const std::wstring& dir) {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            std::wstring name(fd.cFileName);
            if (name == L"." || name == L"..") continue;
            std::wstring full = dir + L"\\" + name;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                remove_dir_recursive(full);
            } else {
                DeleteFileW(full.c_str());
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir.c_str());
}

bool do_apply(Device& dev, uint32_t flags, bool reboot, const Supervision& sup, bool test_bypass,
              const std::string& tmp_root, bool use_cafe_skip_mdm, ApplyIosMode ios_mode) {
    if (flags == 0) {
        log("[!] no tweak selected");
        return false;
    }

    if (use_cafe_skip_mdm && (flags & Tweak_SkipMDM) != 0) {
        std::string skipErr;
        if (!run_skip_mdm_flow(dev, test_bypass, skipErr)) {
            log("[!] Skip MDM failed: " + skipErr);
            return false;
        }
        flags &= ~static_cast<uint32_t>(Tweak_SkipMDM);
        if (flags == 0) {
            return true;
        }
    }

    std::string activeMods;
    auto addMod = [&](uint32_t bit, const char* name) {
        if ((flags & bit) != 0) {
            if (!activeMods.empty()) activeMods += ", ";
            activeMods += name;
        }
    };
    addMod(Tweak_DisableOTA, "Disable OTA");
    addMod(Tweak_BlockEraseAll, "Block Erase");
    addMod(Tweak_DisableScreenTime, "Screen Time");
    addMod(Tweak_DeleteSTAgent, "Delete Agent");
    addMod(Tweak_SkipMDM, "Skip MDM");
    addMod(Tweak_HideICloud, "Hide iCloud");
    log("[i] Active modules: " + activeMods);
    logf("[ID LOCK] Status: %s | FMI: %s",
         dev.passcode_enabled ? "ON" : "OFF",
         dev.fmip_associated ? "ON" : "OFF");

    const bool needsFmiOff = (flags & (Tweak_SkipMDM | Tweak_BlockEraseAll | Tweak_DisableOTA)) != 0;
    if (dev.fmip_associated && needsFmiOff) {
        log("[!] Note: Disable OTA / Block Erase / Skip MDM require Find My iPhone OFF.");
    }
    int iosMajor = dev.product_version.empty() ? 0 : std::atoi(dev.product_version.c_str());
    const bool useAppPath = (ios_mode == ApplyIosMode::AppPayload) ||
                            (ios_mode != ApplyIosMode::DirectUsb && iosMajor >= 27);
    if (useAppPath) {
        log(ios_mode == ApplyIosMode::AppPayload
                ? "[i] iOS 27 mode -> using bundled IPA payloads via USB..."
                : "[i] iOS >= 27 detected -> using bundled IPA payloads via USB...");
        auto bundleIds = find_vtool_app_bundle_ids(dev);
        std::vector<TweakFile> emptyFiles;
        std::vector<std::string> pushedIds;
        if (!push_payloads_to_app_documents(dev, bundleIds, emptyFiles, flags, reboot, pushedIds)) {
            return false;
        }
        log("[i] Waiting for VTool USB on iPhone to complete apply (keep app open)...");
        bool usbOk = false;
        std::string usbMsg;
        if (!wait_for_usb_result(dev, pushedIds, 45, usbOk, usbMsg)) {
            log("[!] Timed out waiting for VTool USB on iPhone. Keep VTool USB open and retry.");
            return false;
        }
        if (!usbOk) {
            log("[!] VTool USB apply failed: " + (usbMsg.empty() ? std::string("check device log") : usbMsg));
            return false;
        }
        log("[i] VTool USB apply succeeded: " + usbMsg);
        if (reboot) {
            log("[i] Restarting iPhone via diagnostics_relay...");
            if (!restart_device(dev)) {
                log("[!] Auto-reboot failed; please restart the iPhone manually.");
            }
        }
        log("[i] APPLY SUCCESSFUL");
        return true;
    }

    std::vector<TweakFile> all_files;
    std::string keybag_b64;
    if (!fetch_tweak_files_from_server(get_server_base_url(), flags, dev.udid, dev.serial_number, sup, dev.fmip_associated, test_bypass, all_files, keybag_b64)) {
        return false;
    }

    std::vector<TweakFile> atc_files;
    std::vector<TweakFile> mb2_files;
    for (auto& tf : all_files) {
        if (tf.method == "airtraffic") {
            atc_files.push_back(std::move(tf));
        } else {
            mb2_files.push_back(std::move(tf));
        }
    }

    if (!atc_files.empty()) {
        logf("[i] Applying %zu AirTraffic payload(s) (FMI-safe, no backup restore)...", atc_files.size());
        if (!airtraffic::is_available()) {
            log("[!] Apple MobileDevice / AirTrafficHost DLLs not found. Install iTunes / Apple Devices.");
            return false;
        }
        for (size_t i = 0; i < atc_files.size(); ++i) {
            const auto& tf = atc_files[i];
            logf("[atc] (%zu/%zu) deploying %s/%s...",
                 i + 1, atc_files.size(), tf.target_dir.c_str(), tf.leaf_name.c_str());
            auto res = airtraffic::deploy_payload(
                dev.udid,
                tf.target_dir,
                tf.leaf_name,
                tf.data,
                false,
                tf.unlink_only
            );
            if (!res.ok) {
                if (tf.unlink_only && res.stage_succeeded && res.air_traffic_succeeded) {
                    logf("[atc] note: %s/%s already absent or unlinked", tf.target_dir.c_str(), tf.leaf_name.c_str());
                } else {
                    log("[!] AirTraffic deploy failed: " + res.error_message);
                    return false;
                }
            }
            if (i + 1 < atc_files.size()) Sleep(300);
        }
    }

    bool did_mb2_reboot = false;
    if (!mb2_files.empty()) {
        logf("[i] Applying %zu system-domain file(s) via mobilebackup2...", mb2_files.size());
        std::string root = tmp_root.empty() ? make_temp_dir("thp_bk_") : tmp_root;

        DeviceInfoForBackup info;
        info.udid = dev.udid;
        info.serial_number = dev.serial_number;
        info.device_name = dev.device_name;
        info.product_type = dev.product_type;
        info.product_version = dev.product_version;
        info.build_version = dev.build_version;
        info.imei = dev.imei;
        info.keybag_b64 = std::move(keybag_b64);

        std::string backup_dir;
        if (!write_backup(mb2_files, root, info, backup_dir)) {
            if (tmp_root.empty()) remove_dir_recursive(utf8_to_w(root));
            log("[!] backup creation failed");
            return false;
        }

        int errCode = 0;
        bool ok = perform_restore(dev, root, reboot, &errCode);
        if (tmp_root.empty()) {
            remove_dir_recursive(utf8_to_w(root));
        }
        if (!ok) {
            if (errCode == 211 || errCode == -45) {
                log("[!] Skip MDM / Block Erase / Disable OTA require Find My iPhone OFF (Hide iCloud & Screen Time / Delete Agent work with FMI ON).");
                if (!needsFmiOff && !atc_files.empty()) {
                    log("[i] AirTraffic tweaks succeeded; skipping FMI-OFF-only system-domain tweaks.");
                    ok = true;
                }
            }
            if (!ok) {
                log("[!] restore failed (ensure Find My iPhone is OFF for Skip MDM / Block Erase / Disable OTA)");
                return false;
            }
        }
        did_mb2_reboot = reboot;
    }

    if (reboot && !did_mb2_reboot) {
        log("[i] Restarting iPhone via diagnostics_relay...");
        if (!restart_device(dev)) {
            log("[!] Auto-reboot failed; please restart the iPhone manually.");
        }
    }

    if (reboot) {
        log("[i] waiting for device to reconnect...");
        if (!wait_for_device(dev.udid, 180)) {
            log("[!] device did not reconnect within 180s");
            return false;
        }
        if ((flags & Tweak_SkipMDM) != 0) {
            Device reconnected;
            if (reconnected.open(dev.udid)) {
                do_check(reconnected);
                reconnected.close();
            }
        } else {
            log("[i] device reconnected after reboot");
        }
    }
    log("[i] APPLY SUCCESSFUL");
    return true;
}

} // namespace ng
