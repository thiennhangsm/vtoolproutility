#ifndef MINIMUXER_BRIDGE_H
#define MINIMUXER_BRIDGE_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
int32_t minimuxer_start(void);
void    minimuxer_stop(void);
const char *minimuxer_version(void);

const char *kratius_platform_serial_cstr(void);
const char *minimuxer_get_serial(void);
/** After start: lockdown/rp/udid flags for loaded pairing file. */
const char *minimuxer_pairing_status(void);
/** Lockdown UniqueDeviceID when session works (empty if unavailable). */
const char *minimuxer_get_udid(void);
const char *minimuxer_get_device_udid(void);
/** Returns 0 if StartSession + UniqueDeviceID work on loopback; else see minimuxer_last_error. */
int32_t minimuxer_probe_lockdown_session(void);
/** Returns 0 if RP/RSD MobileBackup2 path is reachable (27.2+ wireless pair). */
int32_t minimuxer_probe_rp_restore_ready(void);
int32_t minimuxer_start_with_paths(const char *pairing_path, const char *log_dir);
/** On-device lockdownd self-pair; writes pairingfile.mobiledevicepairing. Returns 10 while user approval is pending. */
int32_t minimuxer_auto_pair(const char *save_path);
/** Copy lockdown keys from merged PC plist to sidecar before switching to Pair with host. */
int32_t minimuxer_preserve_lockdown_sidecar_from_main(const char *main_path);
/** Pair lockdown into sidecar when main file is wireless RP-only (iOS 27 Pair with host). */
int32_t minimuxer_lockdown_sidecar_autopair(const char *main_path);
int32_t minimuxer_enable_wireless_lockdown(void);
/** Prefer this IPv4 for lockdownd / MobileBackup2 loopback (e.g. 10.7.1.1 from LocalDevVPN utun). */
int32_t minimuxer_set_lockdown_host(const char *host);
int32_t minimuxer_extract_zip(const char *zip_path, const char *dest_dir);
int32_t minimuxer_create_backup(const char *backup_path);
int32_t minimuxer_restore_backup(const char *backup_path);
const char *minimuxer_last_error(void);
void    minimuxer_mb2_cancel(void);
void    minimuxer_cancel_restore(void);
/** Settings → Pair with host display name (set from Swift before pairable_host_start). */
int32_t minimuxer_set_rp_host_label(const char *label);
/** iOS 26.4+ Remote Pairing pairable-host listener. Returns 12 while waiting for Settings pair-to-host. */
int32_t minimuxer_pairable_host_start(const char *save_path, uint16_t bind_port);
void    minimuxer_pairable_host_reset(void);
int32_t minimuxer_runtime_warmup(void);
int32_t minimuxer_pairable_host_poll(void);
uint16_t minimuxer_pairable_listen_port(void);
const char *minimuxer_pairable_pin(void);
/** listening | awaiting_settings_tap | ios_connected | pin_ready | pinless_pairing | paired | failed */
const char *minimuxer_pairable_phase(void);
const char *minimuxer_pairable_mdns_identifier(void);
const char *minimuxer_pairable_mdns_auth_tag(void);
const char *minimuxer_pairable_mdns_wire_ver(void);
/** 1 when core registered `_remotepairing-pairable-host._tcp` via mDNS. */
int32_t minimuxer_pairable_mdns_ready(void);
/** IPv4 string used in the mDNS A record (Wi‑Fi when configured). */
const char *minimuxer_pairable_mdns_ipv4(void);
int32_t minimuxer_rp_loopback_pair_start(const char *save_path);
int32_t minimuxer_rp_loopback_pair_poll(void);
int32_t minimuxer_submit_rp_pin(const char *pin);
int32_t minimuxer_rp_awaiting_pin(void);
void minimuxer_rp_set_remotepairing_port(uint16_t port);
/** TCP scan Wi‑Fi/loopback for RPPairing magic; returns 0 if not found. */
uint16_t minimuxer_discover_remotepairing_port(void);
int32_t minimuxer_rp_add_peer_host(const char *host);
void minimuxer_rp_clear_peer_hosts(void);
int32_t minimuxer_rp_pair_to(const char *host, uint16_t port, const char *save_path);
#ifdef __cplusplus
}
#endif
#endif
