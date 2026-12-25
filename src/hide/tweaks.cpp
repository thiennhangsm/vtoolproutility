#include "tweaks.hpp"
#include "autosign.hpp"
#include "obf.hpp"
#include "protect.hpp"
#include "util.hpp"
#include "vmp_sdk.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace ng {

VMP_NOINLINE std::string get_server_base_url() {
    VMP_BEGIN_ULTRA("Tweaks_GetServerBase");
    std::string url = OBF("https://auto-dns-hacmac.jonson-server.workers.dev/v1");
#ifdef _DEBUG
    wchar_t exePath[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::wstring dir(exePath);
    size_t pos = dir.find_last_of(L"\\/");
    dir = (pos == std::wstring::npos) ? L"." : dir.substr(0, pos);
    std::string cfgPath = w_to_utf8(dir + L"\\server.txt");
    std::vector<uint8_t> raw;
    if (read_file(cfgPath, raw) && !raw.empty()) {
        std::string s(raw.begin(), raw.end());
        while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ' || s.back() == '/')) {
            s.pop_back();
        }
        if (!s.empty()) url = std::move(s);
    }
#endif
    VMP_END();
    return url;
}

VMP_NOINLINE bool fetch_tweak_files_from_server(const std::string& server_base,
                                                uint32_t flags,
                                                const std::string& udid,
                                                const std::string& serial,
                                                const Supervision& sup,
                                                bool fmi_on,
                                                bool test_bypass,
                                                std::vector<TweakFile>& out_files,
                                                std::string& out_keybag_b64) {
    VMP_BEGIN_ULTRA("Tweaks_FetchPayload");
    bool success = false;
    do {
        protect::VerifyRuntimeIntegrity();
        out_files.clear();
        out_keybag_b64.clear();
        if (flags == 0) break;

        std::string base = server_base.empty() ? get_server_base_url() : server_base;
        while (!base.empty() && base.back() == '/') base.pop_back();

        std::string url = base + OBF("/tw?action=fetch") +
            OBF("&mask=") + std::to_string(flags) +
            OBF("&udid=") + autosign::UrlEncode(udid) +
            OBF("&sn=") + autosign::UrlEncode(serial) +
            OBF("&sup=") + (sup.enabled ? "1" : "0") +
            OBF("&fmi=") + (fmi_on ? "1" : "0") +
            OBF("&test_bypass=") + (test_bypass ? "1" : "0");

        log("[i] Fetching tweak payload from server...");
        int httpCode = 0;
        std::string body;
        if (!autosign::HttpGetRaw(url, OBF("Accept: application/json\r\nCache-Control: no-cache\r\n"), &httpCode, body, 20000)) {
            log("[!] Cannot reach payload server");
            break;
        }

        autosign::JsonVal root;
        if (!autosign::ParseJson(body, root) || !root.get(OBF("ok")).as_bool(false)) {
            std::string err = root.get(OBF("error")).as_str("Server rejected payload request");
            log("[!] Payload server error: " + err);
            break;
        }

        out_keybag_b64 = root.get(OBF("keybag_b64")).as_str();
        const auto& arr = root.get(OBF("files"));
        if (arr.type != autosign::JsonVal::Array || arr.arr.empty()) {
            log("[!] Server returned 0 tweak files");
            break;
        }

        const std::string kMethod = OBF("method");
        const std::string kMb2 = OBF("mb2");
        const std::string kDomain = OBF("domain");
        const std::string kRelPath = OBF("rel_path");
        const std::string kTargetDir = OBF("target_dir");
        const std::string kLeafName = OBF("leaf_name");
        const std::string kUnlinkOnly = OBF("unlink_only");
        const std::string kMode = OBF("mode");
        const std::string kUid = OBF("uid");
        const std::string kGid = OBF("gid");
        const std::string kDataB64 = OBF("data_b64");
        const std::string kAirtraffic = OBF("airtraffic");

        for (const auto& item : arr.arr) {
            TweakFile tf;
            tf.method = item.get(kMethod).as_str(kMb2);
            tf.domain = item.get(kDomain).as_str();
            tf.rel_path = item.get(kRelPath).as_str();
            tf.target_dir = item.get(kTargetDir).as_str();
            tf.leaf_name = item.get(kLeafName).as_str();
            tf.unlink_only = item.get(kUnlinkOnly).as_bool(false);
            tf.mode = static_cast<uint16_t>(item.get(kMode).as_int(0100644));
            tf.uid = static_cast<uint32_t>(item.get(kUid).as_int(501));
            tf.gid = static_cast<uint32_t>(item.get(kGid).as_int(501));
            tf.data = base64_decode(item.get(kDataB64).as_str());
            bool validAtc = (tf.method == kAirtraffic && !tf.target_dir.empty() && !tf.leaf_name.empty());
            bool validMb2 = (tf.method != kAirtraffic && !tf.domain.empty() && !tf.rel_path.empty());
            if (validAtc || validMb2) {
                logf("[payload] item ready (%zu bytes)", tf.data.size());
                out_files.push_back(std::move(tf));
            }
        }

        logf("[i] Downloaded %zu payload files from server", out_files.size());
        success = !out_files.empty();
    } while (false);
    VMP_END();
    return success;
}

} // namespace ng
