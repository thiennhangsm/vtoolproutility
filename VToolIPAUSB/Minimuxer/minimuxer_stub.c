#include <stdint.h>

/*
 * Linked placeholder so the app builds/runs with minimuxer symbols resolved.
 * Replace Minimuxer/libminimuxer.a with a real aarch64-apple-ios build of
 * SideStore/minimuxer (Rust) that exports these symbols to enable the live core.
 */
__attribute__((used, visibility("default")))
int32_t minimuxer_start(void) {
    return -2; /* stub: core not embedded */
}

__attribute__((used, visibility("default")))
int32_t minimuxer_start_with_paths(const char *pairing_path, const char *log_dir) {
    (void)pairing_path;
    (void)log_dir;
    return -2; /* stub: core not embedded */
}

__attribute__((used, visibility("default")))
int32_t minimuxer_auto_pair(const char *save_path) {
    (void)save_path;
    return -2; /* stub: core not embedded */
}

__attribute__((used, visibility("default")))
int32_t minimuxer_enable_wireless_lockdown(void) {
    return -2; /* stub: core not embedded */
}

__attribute__((used, visibility("default")))
void minimuxer_stop(void) {
}

__attribute__((used, visibility("default")))
const char *minimuxer_version(void) {
    return "stub linked (replace Minimuxer/libminimuxer.a with real arm64 iOS build)";
}

__attribute__((used, visibility("default")))
const char *minimuxer_get_serial(void) {
    return "";
}

__attribute__((used, visibility("default")))
const char *minimuxer_pairing_status(void) {
    return "lockdown=false rp=false udid_in_file=false udid=—";
}

__attribute__((used, visibility("default")))
const char *minimuxer_get_udid(void) {
    return "";
}

const char *minimuxer_get_device_udid(void) {
    return "";
}

__attribute__((used, visibility("default")))
int32_t minimuxer_probe_lockdown_session(void) {
    return -2;
}

__attribute__((used, visibility("default")))
int32_t minimuxer_extract_zip(const char *zip_path, const char *dest_dir) {
    (void)zip_path;
    (void)dest_dir;
    return -2; /* stub: core not embedded */
}

__attribute__((used, visibility("default")))
int32_t minimuxer_create_backup(const char *backup_path) {
    (void)backup_path;
    return -2; /* stub: core not embedded */
}

__attribute__((used, visibility("default")))
int32_t minimuxer_restore_backup(const char *backup_path) {
    (void)backup_path;
    return -2; /* stub: core not embedded */
}

__attribute__((used, visibility("default")))
const char *minimuxer_last_error(void) {
    return "stub linked (replace Minimuxer/libminimuxer.a with real arm64 iOS build)";
}

__attribute__((used, visibility("default")))
void minimuxer_mb2_cancel(void) {
}

__attribute__((used, visibility("default")))
void minimuxer_cancel_restore(void) {
}
