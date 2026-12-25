use log::{info, warn};
use plist::Value;
use plist_plus::Plist;
use rusty_libimobiledevice::idevice;
use rusty_libimobiledevice::services::lockdownd::LockdowndClient;
use std::ffi::{c_void, CStr, CString};
use std::fs::{self, File};
use std::io::{Read, Write};
use std::os::raw::{c_char, c_int};
use std::path::{Component, Path, PathBuf};
use std::sync::atomic::Ordering;

use crate::RustyPlistConversion;

// MobileBackup2 raw stream chunk status codes (from libimobiledevice / idevicebackup2)
const CODE_SUCCESS: u8 = 0x00;
const CODE_ERROR_LOCAL: u8 = 0x06;
const CODE_ERROR_REMOTE: u8 = 0x0b;
const CODE_FILE_DATA: u8 = 0x0c;

const MB2_MULTI_STATUS: c_int = -13;
const IDEVICE_LOOKUP_USBMUX: c_int = 1 << 1;
const IDEVICE_LOOKUP_NETWORK: c_int = 1 << 2;
const IDEVICE_LOOKUP_PREFER_NETWORK: c_int = 1 << 3;

type IdeviceT = *mut c_void;
type Mb2ClientT = *mut c_void;
type PlistT = *mut c_void;

extern "C" {
    fn idevice_new_with_options(
        device: *mut IdeviceT,
        udid: *const c_char,
        options: c_int,
    ) -> c_int;
    fn idevice_free(device: IdeviceT) -> c_int;

    fn mobilebackup2_client_start_service(
        device: IdeviceT,
        client: *mut Mb2ClientT,
        label: *const c_char,
    ) -> c_int;
    fn mobilebackup2_client_free(client: Mb2ClientT) -> c_int;
    fn mobilebackup2_version_exchange(
        client: Mb2ClientT,
        local_versions: *mut f64,
        count: c_char,
        remote_version: *mut f64,
    ) -> c_int;
    fn mobilebackup2_send_request(
        client: Mb2ClientT,
        request: *const c_char,
        target_identifier: *const c_char,
        source_identifier: *const c_char,
        options: PlistT,
    ) -> c_int;
    fn mobilebackup2_send_message(
        client: Mb2ClientT,
        message: *const c_char,
        options: PlistT,
    ) -> c_int;
    fn mobilebackup2_receive_message(
        client: Mb2ClientT,
        msg_plist: *mut PlistT,
        dlmessage: *mut *mut c_char,
    ) -> c_int;
    fn mobilebackup2_send_raw(
        client: Mb2ClientT,
        data: *const c_char,
        length: u32,
        bytes: *mut u32,
    ) -> c_int;
    fn mobilebackup2_receive_raw(
        client: Mb2ClientT,
        data: *mut c_char,
        length: u32,
        bytes: *mut u32,
    ) -> c_int;
    fn mobilebackup2_send_status_response(
        client: Mb2ClientT,
        status_code: c_int,
        status1: *const c_char,
        status2: PlistT,
    ) -> c_int;
    fn free(ptr: *mut c_void);
}

/// Safe RAII wrapper directly over libimobiledevice's mobilebackup2 C API.
/// Avoids buffer-overflow and non-NUL-terminated string bugs in rusty_libimobiledevice's wrapper.
struct Mb2Session {
    device: IdeviceT,
    client: Mb2ClientT,
}

impl Mb2Session {
    fn connect(udid: &str, label: &str) -> Result<Self, String> {
        let udid_c = CString::new(udid).map_err(|e| format!("invalid udid: {e}"))?;
        let label_c = CString::new(label).map_err(|e| format!("invalid label: {e}"))?;

        let mut device: IdeviceT = std::ptr::null_mut();
        let rc = unsafe {
            idevice_new_with_options(
                &mut device,
                udid_c.as_ptr(),
                IDEVICE_LOOKUP_USBMUX | IDEVICE_LOOKUP_NETWORK | IDEVICE_LOOKUP_PREFER_NETWORK,
            )
        };
        if rc != 0 || device.is_null() {
            return Err(format!("idevice_new_with_options failed (code {rc})"));
        }

        let mut client: Mb2ClientT = std::ptr::null_mut();
        let rc = unsafe {
            mobilebackup2_client_start_service(device, &mut client, label_c.as_ptr())
        };
        if rc != 0 || client.is_null() {
            unsafe { idevice_free(device) };
            return Err(format!(
                "mobilebackup2_client_start_service failed (code {rc})"
            ));
        }

        Ok(Self { device, client })
    }

    fn version_exchange(&self, mut versions: Vec<f64>) -> Result<f64, String> {
        let mut remote_version: f64 = 0.0;
        let rc = unsafe {
            mobilebackup2_version_exchange(
                self.client,
                versions.as_mut_ptr(),
                versions.len() as c_char,
                &mut remote_version,
            )
        };
        if rc != 0 {
            return Err(format!("mobilebackup2_version_exchange failed (code {rc})"));
        }
        Ok(remote_version)
    }

    fn send_request(
        &self,
        request: &str,
        target: &str,
        source: &str,
        options: Option<&Plist>,
    ) -> Result<(), String> {
        let req_c = CString::new(request).map_err(|e| format!("invalid request: {e}"))?;
        let target_c = CString::new(target).map_err(|e| format!("invalid target: {e}"))?;
        let source_c = CString::new(source).map_err(|e| format!("invalid source: {e}"))?;
        let opts_ptr = options
            .map(|p| p.get_pointer())
            .unwrap_or(std::ptr::null_mut());

        let rc = unsafe {
            mobilebackup2_send_request(
                self.client,
                req_c.as_ptr(),
                target_c.as_ptr(),
                source_c.as_ptr(),
                opts_ptr,
            )
        };
        if rc != 0 {
            return Err(format!("mobilebackup2_send_request({request}) failed (code {rc})"));
        }
        Ok(())
    }

    fn send_message(&self, message: Option<&str>, options: &Plist) -> Result<(), String> {
        let msg_c = match message {
            Some(m) => Some(CString::new(m).map_err(|e| format!("invalid message: {e}"))?),
            None => None,
        };
        let msg_ptr = msg_c.as_ref().map(|c| c.as_ptr()).unwrap_or(std::ptr::null());
        let rc = unsafe {
            mobilebackup2_send_message(self.client, msg_ptr, options.get_pointer())
        };
        if rc != 0 {
            return Err(format!("mobilebackup2_send_message failed (code {rc})"));
        }
        Ok(())
    }

    fn receive_message(&self) -> Result<(String, Value), String> {
        let mut msg_plist: PlistT = std::ptr::null_mut();
        let mut dlmsg_ptr: *mut c_char = std::ptr::null_mut();

        let rc = unsafe {
            mobilebackup2_receive_message(self.client, &mut msg_plist, &mut dlmsg_ptr)
        };
        if rc != 0 {
            if !dlmsg_ptr.is_null() {
                unsafe { free(dlmsg_ptr as *mut c_void) };
            }
            return Err(format!("mobilebackup2_receive_message failed (code {rc})"));
        }

        let dlmsg = if dlmsg_ptr.is_null() {
            String::new()
        } else {
            let s = unsafe { CStr::from_ptr(dlmsg_ptr) }
                .to_string_lossy()
                .into_owned();
            unsafe { free(dlmsg_ptr as *mut c_void) };
            s
        };

        let val = if msg_plist.is_null() {
            Value::Dictionary(plist::Dictionary::new())
        } else {
            let pl: Plist = msg_plist.into();
            Value::from_plist_plus(pl).unwrap_or_else(|_| Value::Dictionary(plist::Dictionary::new()))
        };

        Ok((dlmsg, val))
    }

    fn send_status_response(
        &self,
        code: c_int,
        status1: Option<&str>,
        status2: Option<&Plist>,
    ) -> Result<(), String> {
        let s1_c = match status1 {
            Some(s) => Some(CString::new(s).map_err(|e| format!("invalid status1: {e}"))?),
            None => None,
        };
        let s1_ptr = s1_c.as_ref().map(|c| c.as_ptr()).unwrap_or(std::ptr::null());
        let s2_ptr = status2
            .map(|p| p.get_pointer())
            .unwrap_or(std::ptr::null_mut());

        let rc = unsafe {
            mobilebackup2_send_status_response(self.client, code, s1_ptr, s2_ptr)
        };
        if rc != 0 {
            return Err(format!(
                "mobilebackup2_send_status_response({code}) failed (code {rc})"
            ));
        }
        Ok(())
    }

    fn send_raw_all(&self, data: &[u8]) -> Result<(), String> {
        let mut offset = 0usize;
        while offset < data.len() {
            let chunk = &data[offset..];
            let to_send = chunk.len().min(u32::MAX as usize) as u32;
            let mut sent: u32 = 0;
            let rc = unsafe {
                mobilebackup2_send_raw(
                    self.client,
                    chunk.as_ptr() as *const c_char,
                    to_send,
                    &mut sent,
                )
            };
            if rc != 0 {
                return Err(format!("mobilebackup2_send_raw failed (code {rc})"));
            }
            if sent == 0 {
                return Err("mobilebackup2_send_raw wrote 0 bytes".to_string());
            }
            offset += sent as usize;
        }
        Ok(())
    }

    fn recv_raw_exact(&self, buf: &mut [u8]) -> Result<(), String> {
        let mut offset = 0usize;
        while offset < buf.len() {
            let remaining = &mut buf[offset..];
            let to_read = remaining.len().min(u32::MAX as usize) as u32;
            let mut recvd: u32 = 0;
            let rc = unsafe {
                mobilebackup2_receive_raw(
                    self.client,
                    remaining.as_mut_ptr() as *mut c_char,
                    to_read,
                    &mut recvd,
                )
            };
            if rc != 0 {
                return Err(format!("mobilebackup2_receive_raw failed (code {rc})"));
            }
            if recvd == 0 {
                return Err("mobilebackup2_receive_raw returned EOF (0 bytes)".to_string());
            }
            offset += recvd as usize;
        }
        Ok(())
    }

    fn send_u32_be(&self, val: u32) -> Result<(), String> {
        self.send_raw_all(&val.to_be_bytes())
    }

    fn recv_u32_be(&self) -> Result<u32, String> {
        let mut buf = [0u8; 4];
        self.recv_raw_exact(&mut buf)?;
        Ok(u32::from_be_bytes(buf))
    }
}

impl Drop for Mb2Session {
    fn drop(&mut self) {
        unsafe {
            if !self.client.is_null() {
                mobilebackup2_client_free(self.client);
            }
            if !self.device.is_null() {
                idevice_free(self.device);
            }
        }
    }
}

/// Safely resolves a relative MobileBackup2 path under `backup_root`,
/// stripping an optional leading `<udid>/` or `<source_udid>/` prefix and rejecting `..` traversal.
fn resolve_rel_path(
    backup_root: &Path,
    udid: &str,
    source_udid: &str,
    rel: &str,
) -> Result<PathBuf, String> {
    let trimmed = rel.trim_start_matches('/').replace('\\', "/");
    let stripped = if trimmed == udid || trimmed == source_udid {
        ""
    } else if let Some(rest) = trimmed.strip_prefix(&format!("{udid}/")) {
        rest
    } else if let Some(rest) = trimmed.strip_prefix(&format!("{source_udid}/")) {
        rest
    } else {
        trimmed.as_str()
    };

    let mut out = backup_root.to_path_buf();
    for comp in Path::new(stripped).components() {
        match comp {
            Component::Normal(seg) => out.push(seg),
            Component::CurDir => {}
            Component::ParentDir | Component::RootDir | Component::Prefix(_) => {
                return Err(format!("unsafe backup path rejected: {rel}"));
            }
        }
    }
    Ok(out)
}

/// Finds an existing file for a MobileBackup2 download request, supporting
/// `<root>/<rel>`, `<root>/<xx>/<hash>`, `<root>/Files/<xx>/<hash>`, and flat `<root>/<hash>` layouts.
fn find_backup_file(
    backup_root: &Path,
    udid: &str,
    source_udid: &str,
    name: &str,
) -> Option<PathBuf> {
    if let Ok(direct) = resolve_rel_path(backup_root, udid, source_udid, name) {
        if direct.is_file() {
            return Some(direct);
        }
    }
    let norm = name.replace('\\', "/");
    let bare = norm
        .strip_prefix(&format!("{udid}/"))
        .or_else(|| norm.strip_prefix(&format!("{source_udid}/")))
        .unwrap_or(norm.as_str())
        .trim_start_matches('/');
    if !bare.contains('/') && bare.len() >= 2 {
        let sub = &bare[0..2];
        let p = backup_root.join("Files").join(sub).join(bare);
        if p.is_file() {
            return Some(p);
        }
        let p2 = backup_root.join(sub).join(bare);
        if p2.is_file() {
            return Some(p2);
        }
    }
    // Also handle `<xx>/<hash>` stored flat in backup_root or under `Files/`
    if let Some(leaf) = bare.rsplit('/').next() {
        let flat = backup_root.join(leaf);
        if flat.is_file() {
            return Some(flat);
        }
    }
    let p_files = backup_root.join("Files").join(bare);
    if p_files.is_file() {
        return Some(p_files);
    }
    None
}

fn read_source_udid(backup_root: &Path) -> Option<String> {
    let info_val = Value::from_file(backup_root.join("Info.plist")).ok()?;
    let dict = info_val.as_dictionary()?;
    dict.get("Unique Identifier")
        .and_then(|v| v.as_string())
        .map(|s| s.to_string())
        .filter(|s| !s.is_empty())
}

fn send_single_file(
    mb2: &Mb2Session,
    backup_root: &Path,
    udid: &str,
    source_udid: &str,
    filename: &str,
) -> Result<Option<String>, String> {
    let name_bytes = filename.as_bytes();
    mb2.send_u32_be(name_bytes.len() as u32)?;
    mb2.send_raw_all(name_bytes)?;

    let local_path = match find_backup_file(backup_root, udid, source_udid, filename) {
        Some(p) => p,
        None => {
            let err_msg = format!("File not found: {filename}");
            warn!("DLMessageDownloadFiles: {err_msg}");
            let mut pkt = Vec::with_capacity(1 + err_msg.len());
            pkt.push(CODE_ERROR_LOCAL);
            pkt.extend_from_slice(err_msg.as_bytes());
            mb2.send_u32_be(pkt.len() as u32)?;
            mb2.send_raw_all(&pkt)?;
            return Ok(Some(err_msg));
        }
    };

    let mut file = match File::open(&local_path) {
        Ok(f) => f,
        Err(e) => {
            let err_msg = format!("Failed to open {filename}: {e}");
            warn!("DLMessageDownloadFiles: {err_msg}");
            let mut pkt = Vec::with_capacity(1 + err_msg.len());
            pkt.push(CODE_ERROR_LOCAL);
            pkt.extend_from_slice(err_msg.as_bytes());
            mb2.send_u32_be(pkt.len() as u32)?;
            mb2.send_raw_all(&pkt)?;
            return Ok(Some(err_msg));
        }
    };

    // Stream file in 32 KiB chunks prefixed with [length: u32 BE][CODE_FILE_DATA]
    let mut buf = vec![0u8; 32 * 1024 + 1];
    buf[0] = CODE_FILE_DATA;
    loop {
        if crate::MB2_CANCEL.load(Ordering::SeqCst) {
            return Err("Transfer cancelled".to_string());
        }
        let n = file
            .read(&mut buf[1..])
            .map_err(|e| format!("read error on {filename}: {e}"))?;
        if n == 0 {
            break;
        }
        mb2.send_u32_be((n + 1) as u32)?;
        mb2.send_raw_all(&buf[..n + 1])?;
    }

    // End of file marker
    mb2.send_u32_be(1)?;
    mb2.send_raw_all(&[CODE_SUCCESS])?;
    Ok(None)
}

fn handle_download_files(
    mb2: &Mb2Session,
    backup_root: &Path,
    udid: &str,
    source_udid: &str,
    msg: &Value,
) -> Result<(), String> {
    let files: Vec<String> = msg
        .as_array()
        .and_then(|arr| arr.get(1))
        .and_then(|v| v.as_array())
        .map(|list| {
            list.iter()
                .filter_map(|v| v.as_string().map(|s| s.to_string()))
                .collect()
        })
        .unwrap_or_default();

    info!("DLMessageDownloadFiles: sending {} file(s)", files.len());
    let mut errors: Vec<(String, String)> = Vec::new();

    for filename in &files {
        if crate::MB2_CANCEL.load(Ordering::SeqCst) {
            return Err("Restore cancelled".to_string());
        }
        if let Some(err_msg) = send_single_file(mb2, backup_root, udid, source_udid, filename)? {
            errors.push((filename.clone(), err_msg));
        }
    }

    // Terminating zero-length filename marks end of file batch
    mb2.send_u32_be(0)?;

    if errors.is_empty() {
        let empty = Plist::new_dict();
        mb2.send_status_response(0, None, Some(&empty))
    } else {
        let mut err_dict = Plist::new_dict();
        for (fname, err_msg) in errors {
            let mut entry = Plist::new_dict();
            let _ = entry.dict_set_item("DLFileErrorString", Plist::new_string(&err_msg));
            let _ = entry.dict_set_item("DLFileErrorCode", Plist::new_uint(2)); // ENOENT
            let _ = err_dict.dict_set_item(&fname, entry);
        }
        mb2.send_status_response(MB2_MULTI_STATUS, Some("Multi status"), Some(&err_dict))
    }
}

fn handle_upload_files(
    mb2: &Mb2Session,
    backup_root: &Path,
    udid: &str,
    source_udid: &str,
) -> Result<(), String> {
    let mut file_count: usize = 0;

    loop {
        if crate::MB2_CANCEL.load(Ordering::SeqCst) {
            return Err("Backup cancelled".to_string());
        }

        let dname_len = mb2.recv_u32_be()?;
        if dname_len == 0 {
            break;
        }
        let mut dname_buf = vec![0u8; dname_len as usize];
        mb2.recv_raw_exact(&mut dname_buf)?;

        let bname_len = mb2.recv_u32_be()?;
        if bname_len == 0 {
            break;
        }
        let mut bname_buf = vec![0u8; bname_len as usize];
        mb2.recv_raw_exact(&mut bname_buf)?;
        let bname = String::from_utf8_lossy(&bname_buf).into_owned();

        let dest_path = resolve_rel_path(backup_root, udid, source_udid, &bname)?;
        if let Some(parent) = dest_path.parent() {
            fs::create_dir_all(parent)
                .map_err(|e| format!("create_dir_all failed for {}: {e}", parent.display()))?;
        }

        let mut out_file = File::create(&dest_path)
            .map_err(|e| format!("create failed for {}: {e}", dest_path.display()))?;

        loop {
            let nlen = mb2.recv_u32_be()?;
            if nlen == 0 {
                break;
            }
            let mut code_buf = [0u8; 1];
            mb2.recv_raw_exact(&mut code_buf)?;
            let code = code_buf[0];
            let payload_len = (nlen - 1) as usize;

            match code {
                CODE_FILE_DATA => {
                    let mut remaining = payload_len;
                    let mut chunk = vec![0u8; remaining.min(64 * 1024)];
                    while remaining > 0 {
                        let to_read = remaining.min(chunk.len());
                        mb2.recv_raw_exact(&mut chunk[..to_read])?;
                        out_file
                            .write_all(&chunk[..to_read])
                            .map_err(|e| format!("write failed for {bname}: {e}"))?;
                        remaining -= to_read;
                    }
                }
                CODE_SUCCESS => {
                    if payload_len > 0 {
                        let mut discard = vec![0u8; payload_len];
                        mb2.recv_raw_exact(&mut discard)?;
                    }
                    break;
                }
                CODE_ERROR_LOCAL | CODE_ERROR_REMOTE => {
                    let mut err_buf = vec![0u8; payload_len];
                    if payload_len > 0 {
                        mb2.recv_raw_exact(&mut err_buf)?;
                    }
                    warn!(
                        "DLMessageUploadFiles remote/local error (0x{code:02x}) for {bname}: {}",
                        String::from_utf8_lossy(&err_buf)
                    );
                    break;
                }
                other => {
                    if payload_len > 0 {
                        let mut discard = vec![0u8; payload_len];
                        mb2.recv_raw_exact(&mut discard)?;
                    }
                    warn!("DLMessageUploadFiles unknown chunk code 0x{other:02x} for {bname}");
                    break;
                }
            }
        }

        file_count += 1;
    }

    info!("DLMessageUploadFiles: received {file_count} file(s)");
    let empty = Plist::new_dict();
    mb2.send_status_response(0, None, Some(&empty))
}

fn handle_contents_of_directory(
    mb2: &Mb2Session,
    backup_root: &Path,
    udid: &str,
    source_udid: &str,
    msg: &Value,
) -> Result<(), String> {
    let rel = msg
        .as_array()
        .and_then(|arr| arr.get(1))
        .and_then(|v| v.as_string())
        .unwrap_or("");

    let dir_path = resolve_rel_path(backup_root, udid, source_udid, rel)?;
    let mut entries_dict = Plist::new_dict();

    if let Ok(read_dir) = fs::read_dir(&dir_path) {
        for entry in read_dir.flatten() {
            let name = entry.file_name().to_string_lossy().into_owned();
            if let Ok(meta) = entry.metadata() {
                let mut info = Plist::new_dict();
                let ftype = if meta.is_dir() {
                    "DLFileTypeDirectory"
                } else {
                    "DLFileTypeRegular"
                };
                let _ = info.dict_set_item("DLFileType", Plist::new_string(ftype));
                let _ = info.dict_set_item("DLFileSize", Plist::new_uint(meta.len()));
                let _ = entries_dict.dict_set_item(&name, info);
            }
        }
    }

    mb2.send_status_response(0, None, Some(&entries_dict))
}

fn handle_create_directory(
    mb2: &Mb2Session,
    backup_root: &Path,
    udid: &str,
    source_udid: &str,
    msg: &Value,
) -> Result<(), String> {
    if let Some(rel) = msg.as_array().and_then(|a| a.get(1)).and_then(|v| v.as_string()) {
        let target = resolve_rel_path(backup_root, udid, source_udid, rel)?;
        fs::create_dir_all(&target)
            .map_err(|e| format!("create_dir_all({}) failed: {e}", target.display()))?;
    }
    mb2.send_status_response(0, None, None)
}

fn handle_move_files(
    mb2: &Mb2Session,
    backup_root: &Path,
    udid: &str,
    source_udid: &str,
    msg: &Value,
) -> Result<(), String> {
    if let Some(map) = msg
        .as_array()
        .and_then(|a| a.get(1))
        .and_then(|v| v.as_dictionary())
    {
        for (src_rel, dst_val) in map {
            if let Some(dst_rel) = dst_val.as_string() {
                let src = resolve_rel_path(backup_root, udid, source_udid, src_rel)?;
                let dst = resolve_rel_path(backup_root, udid, source_udid, dst_rel)?;
                if let Some(parent) = dst.parent() {
                    let _ = fs::create_dir_all(parent);
                }
                if dst.exists() {
                    if dst.is_dir() {
                        let _ = fs::remove_dir_all(&dst);
                    } else {
                        let _ = fs::remove_file(&dst);
                    }
                }
                if src.exists() {
                    fs::rename(&src, &dst).map_err(|e| {
                        format!("rename {} -> {} failed: {e}", src.display(), dst.display())
                    })?;
                }
            }
        }
    }
    let empty = Plist::new_dict();
    mb2.send_status_response(0, None, Some(&empty))
}

fn handle_remove_files(
    mb2: &Mb2Session,
    backup_root: &Path,
    udid: &str,
    source_udid: &str,
    msg: &Value,
) -> Result<(), String> {
    if let Some(list) = msg
        .as_array()
        .and_then(|a| a.get(1))
        .and_then(|v| v.as_array())
    {
        for item in list {
            if let Some(rel) = item.as_string() {
                let target = resolve_rel_path(backup_root, udid, source_udid, rel)?;
                if target.is_dir() {
                    let _ = fs::remove_dir_all(&target);
                } else if target.exists() {
                    let _ = fs::remove_file(&target);
                }
            }
        }
    }
    let empty = Plist::new_dict();
    mb2.send_status_response(0, None, Some(&empty))
}

fn copy_recursive(src: &Path, dst: &Path) -> std::io::Result<()> {
    if src.is_dir() {
        fs::create_dir_all(dst)?;
        for entry in fs::read_dir(src)? {
            let entry = entry?;
            copy_recursive(&entry.path(), &dst.join(entry.file_name()))?;
        }
    } else if src.is_file() {
        if let Some(parent) = dst.parent() {
            fs::create_dir_all(parent)?;
        }
        fs::copy(src, dst)?;
    }
    Ok(())
}

fn handle_copy_item(
    mb2: &Mb2Session,
    backup_root: &Path,
    udid: &str,
    source_udid: &str,
    msg: &Value,
) -> Result<(), String> {
    if let Some(arr) = msg.as_array() {
        if let (Some(src_rel), Some(dst_rel)) = (
            arr.get(1).and_then(|v| v.as_string()),
            arr.get(2).and_then(|v| v.as_string()),
        ) {
            let src = resolve_rel_path(backup_root, udid, source_udid, src_rel)?;
            let dst = resolve_rel_path(backup_root, udid, source_udid, dst_rel)?;
            if src.exists() {
                copy_recursive(&src, &dst).map_err(|e| {
                    format!("copy {} -> {} failed: {e}", src.display(), dst.display())
                })?;
            }
        }
    }
    let empty = Plist::new_dict();
    mb2.send_status_response(0, None, Some(&empty))
}

fn run_mb2_loop(
    mb2: &Mb2Session,
    backup_root: &Path,
    udid: &str,
    source_udid: &str,
) -> Result<(), String> {
    let mut iterations: u32 = 0;

    loop {
        if crate::MB2_CANCEL.load(Ordering::SeqCst) {
            let empty = Plist::new_dict();
            let _ = mb2.send_message(Some("DLMessageDisconnect"), &empty);
            return Err("Operation cancelled".to_string());
        }
        iterations += 1;
        if iterations > 100_000 {
            return Err("mobilebackup2 loop exceeded max iterations".to_string());
        }

        let (msg, msg_val) = mb2.receive_message()?;
        info!("mb2 msg: {} (iter {})", msg, iterations);

        match msg.as_str() {
            "DLMessageDeviceReady" => {
                info!("device ready");
                mb2.send_status_response(0, Some("Success"), None)?;
            }
            "DLMessageProcessMessage" => {
                // In MobileBackup2, DLMessageProcessMessage is [ "DLMessageProcessMessage", { ErrorCode, ErrorDescription, ... } ]
                let dict = msg_val
                    .as_array()
                    .and_then(|a| a.get(1))
                    .and_then(|v| v.as_dictionary())
                    .or_else(|| msg_val.as_dictionary());

                if let Some(d) = dict {
                    let err_code = d
                        .get("ErrorCode")
                        .and_then(|v| v.as_signed_integer())
                        .unwrap_or(0);
                    let err_desc = d
                        .get("ErrorDescription")
                        .and_then(|v| v.as_string())
                        .unwrap_or("");
                    if err_code != 0 {
                        return Err(format!("device error {err_code}: {err_desc}"));
                    }
                    if let Some(err) = d.get("Error") {
                        let s = format!("{err:?}");
                        if s.to_lowercase().contains("cancel") {
                            return Err(format!("device cancelled: {s}"));
                        }
                        return Err(format!("device error: {s}"));
                    }
                }
            }
            "DLMessageDisconnect" | "disconnect" => {
                info!("device requested disconnect");
                break;
            }
            "DLMessageGetFreeDiskSpace" | "DLMessageFreeDiskSpace" => {
                let free_bytes = Plist::new_uint(100_000_000_000u64);
                mb2.send_status_response(0, None, Some(&free_bytes))?;
            }
            "DLContentsOfDirectory" => {
                handle_contents_of_directory(mb2, backup_root, udid, source_udid, &msg_val)?;
            }
            "DLMessageDownloadFiles" => {
                handle_download_files(mb2, backup_root, udid, source_udid, &msg_val)?;
            }
            "DLMessageUploadFiles" => {
                handle_upload_files(mb2, backup_root, udid, source_udid)?;
            }
            "DLMessageCreateDirectory" => {
                handle_create_directory(mb2, backup_root, udid, source_udid, &msg_val)?;
            }
            "DLMessageMoveFiles" | "DLMessageMoveItems" => {
                handle_move_files(mb2, backup_root, udid, source_udid, &msg_val)?;
            }
            "DLMessageRemoveFiles" | "DLMessageRemoveItems" => {
                handle_remove_files(mb2, backup_root, udid, source_udid, &msg_val)?;
            }
            "DLMessageCopyItem" => {
                handle_copy_item(mb2, backup_root, udid, source_udid, &msg_val)?;
            }
            other => {
                if other.contains("Error") || other == "DLMessageError" {
                    return Err(format!("received error message: {other}"));
                }
                warn!("unhandled mb2 message: {other}");
                mb2.send_status_response(0, None, None)?;
            }
        }
    }

    info!("mobilebackup2 message loop ended cleanly.");
    Ok(())
}

/// Restore an unencrypted backup directory via MobileBackup2.
pub fn restore_backup(backup_path: &str) -> Result<(), String> {
    let p = Path::new(backup_path);
    if !p.exists() {
        return Err(format!("backup path does not exist: {backup_path}"));
    }
    if !p.is_dir() {
        return Err(format!("backup path is not a directory: {backup_path}"));
    }

    let required = ["Info.plist", "Manifest.plist", "Manifest.db", "Status.plist"];
    for name in required {
        if !p.join(name).exists() {
            return Err(format!("missing required backup file: {name}"));
        }
    }

    info!("restore backup dir validated at {}", backup_path);
    crate::MB2_CANCEL.store(false, Ordering::SeqCst);
    crate::muxer::target_minimuxer_address();

    let device = idevice::get_first_device()
        .map_err(|e| format!("get_first_device failed: {:?}", e))?;
    let udid = device.get_udid();
    info!("using device udid={udid}");

    let _lockdown = LockdowndClient::new(&device, "minimuxer-backup")
        .map_err(|e| format!("LockdowndClient::new failed: {:?}", e))?;

    let mb2 = Mb2Session::connect(&udid, "minimuxer-backup")?;
    let negotiated = mb2.version_exchange(vec![2.0, 2.1])?;
    info!("mobilebackup2 negotiated version: {}", negotiated);

    let mut opts_plist = Plist::new_dict();
    let _ = opts_plist.dict_set_item("RestoreSystemFiles", Plist::new_bool(true));
    let _ = opts_plist.dict_set_item("RestoreShouldReboot", Plist::new_bool(true));
    let _ = opts_plist.dict_set_item("RestoreDontCopyBackup", Plist::new_bool(true));
    let _ = opts_plist.dict_set_item("RestorePreserveSettings", Plist::new_bool(true));
    let _ = opts_plist.dict_set_item("RestorePreserveCameraRoll", Plist::new_bool(true));
    let _ = opts_plist.dict_set_item("RemoveItemsNotRestored", Plist::new_bool(false));

    let source_udid = read_source_udid(p).unwrap_or_else(|| udid.clone());
    info!("restoring backup source_udid={source_udid} -> target_udid={udid}");

    mb2.send_request("Restore", &udid, &source_udid, Some(&opts_plist))?;
    info!("sent Restore request; entering message loop...");

    run_mb2_loop(&mb2, p, &udid, &source_udid)
}

/// Create a backup of the device into `backup_path` via MobileBackup2.
pub fn create_backup(backup_path: &str) -> Result<(), String> {
    let p = Path::new(backup_path);
    fs::create_dir_all(p)
        .map_err(|e| format!("failed to create backup directory {backup_path}: {e}"))?;

    info!("creating backup at {}", backup_path);
    crate::MB2_CANCEL.store(false, Ordering::SeqCst);
    crate::muxer::target_minimuxer_address();

    let device = idevice::get_first_device()
        .map_err(|e| format!("get_first_device failed: {:?}", e))?;
    let udid = device.get_udid();
    info!("using device udid={udid}");

    let _lockdown = LockdowndClient::new(&device, "minimuxer-backup")
        .map_err(|e| format!("LockdowndClient::new failed: {:?}", e))?;

    let mb2 = Mb2Session::connect(&udid, "minimuxer-backup")?;
    let negotiated = mb2.version_exchange(vec![2.0, 2.1])?;
    info!("mobilebackup2 negotiated version: {}", negotiated);

    let mut opts_plist = Plist::new_dict();
    let _ = opts_plist.dict_set_item("ForceFullBackup", Plist::new_bool(false));

    mb2.send_request("Backup", &udid, &udid, Some(&opts_plist))?;
    info!("sent Backup request; entering message loop...");

    run_mb2_loop(&mb2, p, &udid, &udid)
}

/// Extract a zip archive (such as bundled `PrebuiltBackup.zip`) safely into `dest_dir`.
pub fn extract_zip(zip_path: &str, dest_dir: &str) -> Result<(), String> {
    let file = File::open(zip_path)
        .map_err(|e| format!("failed to open zip {zip_path}: {e}"))?;
    let mut archive = zip::ZipArchive::new(file)
        .map_err(|e| format!("invalid zip archive {zip_path}: {e}"))?;

    let dest = Path::new(dest_dir);
    fs::create_dir_all(dest)
        .map_err(|e| format!("failed to create dest dir {dest_dir}: {e}"))?;

    for i in 0..archive.len() {
        let mut entry = archive
            .by_index(i)
            .map_err(|e| format!("zip entry {i} error: {e}"))?;
        let rel = match entry.enclosed_name() {
            Some(path) => path.to_path_buf(),
            None => continue,
        };
        let out_path = dest.join(rel);
        if entry.is_dir() {
            fs::create_dir_all(&out_path)
                .map_err(|e| format!("mkdir {} failed: {e}", out_path.display()))?;
        } else {
            if let Some(parent) = out_path.parent() {
                fs::create_dir_all(parent)
                    .map_err(|e| format!("mkdir {} failed: {e}", parent.display()))?;
            }
            let mut out_file = File::create(&out_path)
                .map_err(|e| format!("create {} failed: {e}", out_path.display()))?;
            std::io::copy(&mut entry, &mut out_file)
                .map_err(|e| format!("extract {} failed: {e}", out_path.display()))?;
        }
    }

    info!("extracted {} entries from {} into {}", archive.len(), zip_path, dest_dir);
    Ok(())
}
