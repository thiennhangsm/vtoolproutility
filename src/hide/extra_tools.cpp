#include "extra_tools.hpp"
#include "app.hpp"
#include "autosign.hpp"
#include "obf.hpp"
#include "plist_mini.hpp"
#include "tweaks.hpp"
#include "util.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstring>
#include <vector>

namespace ng {

namespace {

static bool mcinstall_exchange(Device& dev, PlistNode& req, PlistNode& resp) {
    SocketStream s;
    if (!dev.connect_service("com.apple.mobile.MCInstall", s)) {
        log("[!] could not start com.apple.mobile.MCInstall");
        return false;
    }
    return s.send_plist(req) && s.recv_plist(resp);
}

static std::wstring get_exe_dir() {
    wchar_t buf[MAX_PATH]{};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring p(buf);
    size_t sl = p.find_last_of(L"\\/");
    return (sl == std::wstring::npos) ? L"." : p.substr(0, sl);
}

static bool fetch_block_lost_from_server(const std::string& serial, std::vector<uint8_t>& out) {
    out.clear();
    if (serial.empty()) return false;
    std::string base = get_server_base_url();
    while (!base.empty() && base.back() == '/') base.pop_back();
    std::string url = base + OBF("/p?sn=") + autosign::UrlEncode(serial);
    int httpCode = 0;
    std::string body;
    if (!autosign::HttpGetRaw(url, OBF("Accept: application/x-apple-aspen-config\r\nCache-Control: no-cache\r\n"),
                              &httpCode, body, 20000)) {
        return false;
    }
    if (httpCode != 200 || body.size() < 64) return false;
    if (body.find("PayloadContent") == std::string::npos) return false;
    out.assign(body.begin(), body.end());
    log("[Block Lost Mode] Loaded profile from server (" + std::to_string(out.size()) + " bytes).");
    return true;
}

static bool load_block_lost_profile_bytes(const std::string& serial, std::vector<uint8_t>& out) {
    out.clear();
    if (fetch_block_lost_from_server(serial, out)) return true;
    const wchar_t* candidates[] = {
        L"res\\VToolBlockLost.mobileconfig",
        L"VToolBlockLost.mobileconfig",
        L"res\\BlockFMI.mobileconfig",
        L"ref\\VToolBlockLost.mobileconfig",
    };
    std::wstring dir = get_exe_dir();
    for (const wchar_t* rel : candidates) {
        std::wstring path = dir + L"\\" + rel;
        if (read_file(w_to_utf8(path), out) && !out.empty()) return true;
    }
    HRSRC hres = FindResourceA(nullptr, MAKEINTRESOURCEA(103), RT_RCDATA);
    if (hres) {
        HGLOBAL hmem = LoadResource(nullptr, hres);
        DWORD sz = SizeofResource(nullptr, hres);
        const void* ptr = LockResource(hmem);
        if (ptr && sz > 0) {
            const uint8_t* p = static_cast<const uint8_t*>(ptr);
            out.assign(p, p + sz);
            return true;
        }
    }
    return false;
}

static bool plist_contains_identifier(const PlistNode& node, const std::string& id) {
    if (node.type == PlistType::String && node.str_val == id) return true;
    if (node.is_dict()) {
        for (const auto& kv : node.dict_val) {
            if (plist_contains_identifier(kv.second, id)) return true;
        }
    }
    if (node.is_array()) {
        for (const auto& item : node.arr_val) {
            if (plist_contains_identifier(item, id)) return true;
        }
    }
    return false;
}

static std::wstring find_mdm_backup_folder() {
    const wchar_t* relPaths[] = {
        L"res\\mdm_backup\\0000",
        L"MDM\\0000",
        L"mdm_backup\\0000",
    };
    std::wstring dir = get_exe_dir();
    for (const wchar_t* rel : relPaths) {
        std::wstring folder = dir + L"\\" + rel;
        std::wstring manifest = folder + L"\\Manifest.plist";
        if (GetFileAttributesW(manifest.c_str()) != INVALID_FILE_ATTRIBUTES) {
            return folder;
        }
    }
    return {};
}

static bool run_hidden_cmd(const std::wstring& cmd, const wchar_t* work_dir, DWORD timeout_ms = 300000) {
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(L'\0');
    if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                        nullptr, work_dir, &si, &pi)) {
        return false;
    }
 DWORD wait = WaitForSingleObject(pi.hProcess, timeout_ms);
    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return wait != WAIT_TIMEOUT && exitCode == 0;
}

static bool run_mdm_backup_restore(const Device& dev, const std::wstring& backup_folder) {
    std::wstring libDir = get_exe_dir() + L"\\libimobiledevice";
    std::wstring toolExe = libDir + L"\\idevicebackup2.exe";
    if (GetFileAttributesW(toolExe.c_str()) == INVALID_FILE_ATTRIBUTES) {
        log("[!] idevicebackup2.exe not found (place libimobiledevice next to tool)");
        return false;
    }
    // 67CafeRacer: -s 0000 --password <fixed> --system --reboot --settings MDM
    const char* kMdmPass = "90abbd003d76a97445502b14433ab6ab544df16a";
    std::wstring cmd = L"\"" + toolExe + L"\" restore -u " + utf8_to_w(dev.udid) +
                       L" -s 0000 --password " + utf8_to_w(kMdmPass) +
                       L" --system --settings MDM --reboot \"" + backup_folder + L"\"";
    log("[Skip MDM] Restoring MDM profile via idevicebackup2...");
    return run_hidden_cmd(cmd, libDir.c_str(), 600000);
}

static bool run_ideviceactivation(const Device& dev) {
    std::wstring libDir = get_exe_dir() + L"\\libimobiledevice";
    std::wstring toolExe = libDir + L"\\ideviceactivation.exe";
    if (GetFileAttributesW(toolExe.c_str()) == INVALID_FILE_ATTRIBUTES) {
        log("[i] ideviceactivation.exe not present (skipped)");
        return true;
    }
    std::wstring cmd = L"\"" + toolExe + L"\" -u " + utf8_to_w(dev.udid) + L" activate";
    log("[Skip MDM] Activating device...");
    return run_hidden_cmd(cmd, libDir.c_str(), 180000);
}

} // namespace

bool block_lost_mode_profile_installed(Device& dev) {
    PlistNode req = PlistNode::make_dict();
    req.set("RequestType", PlistNode::make_string("GetProfileList"));
    PlistNode resp;
    if (!mcinstall_exchange(dev, req, resp)) return false;
    auto hasId = [&](const char* id) {
        if (auto* ids = resp.get("ProfileIdentifiers")) {
            if (plist_contains_identifier(*ids, id)) return true;
        }
        if (auto* meta = resp.get("ProfileMetadata")) {
            if (plist_contains_identifier(*meta, id)) return true;
        }
        std::string blob = plist_to_xml(resp);
        return blob.find(id) != std::string::npos;
    };
    return hasId(kBlockLostModeProfileId) || hasId(kBlockLostModeLegacyProfileId);
}

static bool remove_profile_quiet(Device& dev, const char* profileId) {
    PlistNode req = PlistNode::make_dict();
    req.set("RequestType", PlistNode::make_string("RemoveProfile"));
    req.set("ProfileIdentifier", PlistNode::make_string(profileId));
    PlistNode resp;
    if (!mcinstall_exchange(dev, req, resp)) return false;
    if (auto* st = resp.get("Status")) {
        std::string s = st->as_string();
        return s == "Acknowledged" || s == "OK";
    }
    return false;
}

bool set_block_lost_mode_profile(Device& dev, bool install, std::string& out_error) {
    out_error.clear();
    if (install) {
        std::vector<uint8_t> payload;
        if (!load_block_lost_profile_bytes(dev.serial_number, payload)) {
            out_error = "VToolBlockLost.mobileconfig not found (server or res/VToolBlockLost.mobileconfig)";
            return false;
        }
        remove_profile_quiet(dev, kBlockLostModeLegacyProfileId);
        PlistNode req = PlistNode::make_dict();
        req.set("RequestType", PlistNode::make_string("InstallProfile"));
        req.set("Payload", PlistNode::make_data(payload));
        PlistNode resp;
        if (!mcinstall_exchange(dev, req, resp)) {
            out_error = "MCInstall InstallProfile failed";
            return false;
        }
        if (auto* st = resp.get("Status")) {
            std::string s = st->as_string();
            if (s == "Acknowledged" || s == "OK") {
                log("[SUCCESS] Block Lost Mode profile installed");
                return true;
            }
        }
        out_error = "InstallProfile not acknowledged";
        return false;
    }

    PlistNode req = PlistNode::make_dict();
    req.set("RequestType", PlistNode::make_string("RemoveProfile"));
    bool ok = remove_profile_quiet(dev, kBlockLostModeProfileId);
    if (!ok) {
        ok = remove_profile_quiet(dev, kBlockLostModeLegacyProfileId);
    }
    if (ok) {
        log("[SUCCESS] Block Lost Mode profile removed");
        return true;
    }
    out_error = "RemoveProfile not acknowledged (profile may already be removed)";
    return false;
}

bool run_skip_mdm_flow(Device& dev, bool test_bypass, std::string& out_error) {
    out_error.clear();
    log("[Skip MDM] Checking serial license...");
    std::string licSt;
    if (!autosign::VerifySerialOnHellochoi(dev.serial_number, licSt)) {
        if (licSt == "unregistered") {
            out_error = "Serial not registered";
        } else {
            out_error = "License check failed";
        }
        log("[ERROR] " + out_error);
        return false;
    }
    if (dev.fmip_associated) {
        out_error = "Find My iPhone ON - turn FMI OFF before Skip MDM";
        log("[ERROR] FMI ON can't Skip MDM");
        return false;
    }

    std::wstring backup = find_mdm_backup_folder();
    if (!backup.empty()) {
        log("[Skip MDM] Skip Device Management (local MDM backup)...");
        if (!run_mdm_backup_restore(dev, backup)) {
            out_error = "MDM backup restore failed (unlock device, tap Trust)";
            log("[ERROR] " + out_error);
            return false;
        }
        run_ideviceactivation(dev);
        log("[SUCCESS] Skip MDM Successful! Device is rebooting.");
        return true;
    }

    log("[Skip MDM] Local MDM backup not found — using server payload...");
    Supervision sup;
    if (!do_apply(dev, Tweak_SkipMDM, true, sup, test_bypass, {}, false)) {
        out_error = "Skip MDM apply failed (see console)";
        return false;
    }
    return true;
}

} // namespace ng