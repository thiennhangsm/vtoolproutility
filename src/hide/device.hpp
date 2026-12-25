#pragma once

#include "plist_mini.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ng {

struct UsbmuxDevice {
    uint32_t device_id = 0;
    uint16_t product_id = 0;
    std::string udid;
    std::string connection_type;
};

struct SslState;

class SocketStream {
public:
    SocketStream();
    ~SocketStream();
    SocketStream(const SocketStream&) = delete;
    SocketStream& operator=(const SocketStream&) = delete;
    SocketStream(SocketStream&& o) noexcept;
    SocketStream& operator=(SocketStream&& o) noexcept;

    bool connect_usbmux();
    bool connect_device_port(uint32_t device_id, uint16_t port_host_order);
    bool enable_ssl(const std::string& host_cert_pem, const std::string& host_key_pem);
    void close();
    bool is_open() const { return sock_ != ~0ULL; }

    bool send_all(const void* data, size_t len);
    bool recv_all(void* data, size_t len);
    bool recv_some(void* data, size_t max_len, size_t& out_len);

    bool send_plist(const PlistNode& node);
    bool recv_plist(PlistNode& out);

private:
    uintptr_t sock_ = ~0ULL;
    std::unique_ptr<SslState> ssl_;
};

struct PairRecord {
    std::string host_id;
    std::string system_buid;
    std::string host_cert_pem;
    std::string host_key_pem;
    std::vector<uint8_t> escrow_bag;
    bool valid = false;
};

class Device {
public:
    uint32_t device_id = 0;
    std::string udid;
    std::string serial_number;
    std::string device_name;
    std::string product_type;
    std::string product_version;
    std::string build_version;
    std::string imei;
    std::string activation_state;
    bool passcode_enabled = false;
    bool fmip_associated = false;
    bool backup_encrypted = false;
    PairRecord pair_record;

    static std::vector<UsbmuxDevice> list_devices();
    static bool read_pair_record(const std::string& udid, PairRecord& out);

    bool open(const std::string& target_udid = {});
    void close();
    std::string describe() const;

    bool start_lockdown_session(SocketStream& s, std::string& out_session_id);
    bool start_service(const std::string& service_name, uint16_t& out_port, bool& out_ssl);
    bool connect_service(const std::string& service_name, SocketStream& out_stream);
    bool get_lockdown_value(const std::string& domain, const std::string& key, PlistNode& out);
};

enum class SupportBlockKind {
    None = 0,
    Hardware,
    IosVersion,
    Activation,
    Trust,
    Passcode,
    BackupEncryption,
    UsbService,
};

struct SupportCheckResult {
    bool supported = false;
    bool need_trust = false;
    SupportBlockKind block_kind = SupportBlockKind::None;
    std::string reason;
};

SupportCheckResult check_device_support(Device& dev, bool probe_backup2 = true);
std::wstring support_block_alert_title(SupportBlockKind kind);
std::wstring support_block_status_line(SupportBlockKind kind, const std::string& reason);
bool support_block_notify_dialog(SupportBlockKind kind);
bool get_cloud_config(Device& dev, PlistNode& out);
bool set_cloud_config(Device& dev, const PlistNode& cfg);
bool restart_device(Device& dev);
bool shutdown_device(Device& dev);
bool repair_usb_driver();

} // namespace ng
