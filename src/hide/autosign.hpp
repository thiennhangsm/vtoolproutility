#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace autosign {

enum class SignStage {
    Idle = 0,
    CheckingSerial,
    PreparingSigner,
    PreparingCert,
    WaitingPayment,
    IssuingCert,
    SigningIpa,
    InstallingUsb,
    Done,
    Error
};

struct JsonVal {
    enum Type { Null, Bool, Number, String, Array, Object };
    Type type = Null;
    bool b = false;
    double num = 0.0;
    std::string str;
    std::vector<JsonVal> arr;
    std::map<std::string, JsonVal> obj;

    const JsonVal& get(const std::string& k) const;
    std::string as_str(const std::string& def = {}) const;
    int64_t as_int(int64_t def = 0) const;
    bool as_bool(bool def = false) const;
    bool is_null() const { return type == Null; }
};

bool ParseJson(const std::string& text, JsonVal& out);

struct EmbeddedIpaInfo {
    int mode = 0; // 1 = embedded trailer 67CRIPA1
    uint64_t payload_size = 0;
    uint64_t seed = 0;
    uint64_t payload_offset = 0;
};

EmbeddedIpaInfo ProbeEmbeddedIpa();
bool ExtractEmbeddedIpaToFile(const EmbeddedIpaInfo& info, const std::wstring& out_path);

struct CertBundle {
    std::wstring p12_path;
    std::wstring prov_path;
    std::string password;
    std::string team_name;
    std::string udid;
    bool valid = false;
};

struct FlowSnapshot {
    SignStage stage = SignStage::Idle;
    int progress = 0;
    std::wstring title;
    std::wstring subtitle;
    std::wstring error_detail;
    bool has_payment = false;
    std::string bank_display;
    std::string bank_code;
    std::string account_no;
    std::string account_name;
    std::string memo;
    int64_t amount = 0;
    std::string pay_code;
    std::string qr_payload;
    int remaining_sec = 0;
    bool serial_qr_mode = false;
    std::string serial;
    std::string udid;
    bool installed = false;
};

struct BundlePreset {
    const char* label;
    const char* bundle_id;
};

const std::vector<BundlePreset>& GetBundlePresets();

std::string UrlEncode(const std::string& s);
std::string ResolveVietQrBankBin(const std::string& bank);
std::string BuildVietQrPayload(const std::string& bank_bin, const std::string& account_no, int64_t amount, const std::string& memo);
std::string FormatVnd(int64_t amount);

bool HttpGetRaw(const std::string& url, const std::string& headers, int* out_http_code, std::string& out_body, uint32_t timeout_ms = 15000);
bool VerifySerialOnHellochoi(const std::string& serial, std::string& out_status);
bool GatewayCallJson(const std::string& query, JsonVal& out_json, uint32_t timeout_ms = 20000);

class Manager {
public:
    using LogFn = std::function<void(const std::string&)>;
    using FlowFn = std::function<void(const FlowSnapshot&)>;

    static Manager& Instance();

    void SetCallbacks(LogFn log_fn, FlowFn flow_fn);
    FlowSnapshot Snapshot() const;
    void StartAutoInstall(const std::string& udid, const std::string& serial, const std::string& device_type, const std::string& bundle_id_override, bool test_bypass = false, uint32_t tweak_mask = 1, bool install_only = false);
    void ResetToIdle();
    void Cancel();
    bool IsBusy() const { return busy_.load(); }

private:
    Manager() = default;
    ~Manager();

    void Log(const std::string& msg);
    void SetStage(SignStage st, int prog, const std::wstring& title, const std::wstring& sub);
    void SetError(const std::wstring& title, const std::wstring& detail);
    void Notify();
    bool SleepInterruptibleMs(int ms);

    bool EnsureZsignTool(std::wstring& out_zsign);
    bool FindMatchingLocalCert(const std::string& udid, CertBundle& out_cert);
    bool ObtainOrBuyCert(const std::string& udid, const std::string& serial, const std::string& device_type, CertBundle& out_cert, bool use_cert_ipa = false);
    bool RunZsign(const std::wstring& zsign_exe, const std::wstring& in_ipa, const CertBundle& cert, const std::string& bundle_override, const std::wstring& out_ipa);
    bool InstallIpaOverUsb(const std::string& udid, const std::wstring& signed_ipa, bool developer_pkg = false);

    mutable std::mutex mtx_;
    FlowSnapshot snap_;
    LogFn log_fn_;
    FlowFn flow_fn_;
    std::atomic<bool> busy_{false};
    std::atomic<bool> cancel_{false};
    std::thread worker_;
};

} // namespace autosign
