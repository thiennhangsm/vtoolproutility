use std::cell::RefCell;
use std::ffi::{CStr, CString};
use std::fs::{self, File};
use std::future::Future;
use std::net::{IpAddr, Ipv4Addr, SocketAddr, SocketAddrV4};
use std::os::raw::c_char;
use std::path::{Path, PathBuf};
use std::time::Duration;
use std::pin::Pin;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Mutex, RwLock};

mod pairable_mdns;
mod rppairing;
mod usbmux_loopback;

use idevice::lockdown::LockdownClient;
use idevice::mobilebackup2::{FsBackupDelegate, MobileBackup2Client, RestoreOptions};
use idevice::pairing_file::PairingFile;
use idevice::provider::{IdeviceProvider, TcpProvider};
use idevice::usbmuxd::UsbmuxdAddr;
use plist::Dictionary;
use idevice::remote_pairing::RpPairingFile;
use idevice::{Idevice, IdeviceError, IdeviceService};
use once_cell::sync::Lazy;
use plist::Value;
use tokio::net::TcpStream;
use tokio::runtime::{self, Runtime};
use uuid::Uuid;

static LAST_ERROR: Lazy<Mutex<String>> = Lazy::new(|| Mutex::new(String::new()));
static ACTIVE_PAIRING: Lazy<RwLock<Option<PairingFile>>> = Lazy::new(|| RwLock::new(None));
static ACTIVE_RP_PAIRING: Lazy<RwLock<Option<RpPairingFile>>> = Lazy::new(|| RwLock::new(None));
static PAIRABLE_PIN: Lazy<Mutex<Option<String>>> = Lazy::new(|| Mutex::new(None));
/// Live slot updated as soon as iOS connects (before accept finishes).
static PAIRABLE_PIN_SLOT: Lazy<Mutex<Option<std::sync::Arc<std::sync::Mutex<Option<String>>>>>> =
    Lazy::new(|| Mutex::new(None));

fn sync_pairable_pin_from_slot() {
    let live = match PAIRABLE_PIN_SLOT.lock() {
        Ok(g) => g.clone(),
        Err(_) => None,
    };
    if let Some(slot) = live {
        if let Ok(inner) = slot.lock() {
            if let Ok(mut pin) = PAIRABLE_PIN.lock() {
                *pin = inner.clone();
            }
        }
    }
}
static PAIRABLE_LISTEN_PORT: Lazy<std::sync::atomic::AtomicU16> =
    Lazy::new(|| std::sync::atomic::AtomicU16::new(0));
static PAIRABLE_HOST_BUSY: AtomicBool = AtomicBool::new(false);
static PAIRABLE_RESULT: Lazy<Mutex<Option<Result<(), String>>>> = Lazy::new(|| Mutex::new(None));
static PAIRABLE_PHASE: Lazy<Mutex<String>> =
    Lazy::new(|| Mutex::new("idle".to_string()));

pub(crate) fn set_pairable_phase(phase: &str) {
    if let Ok(mut g) = PAIRABLE_PHASE.lock() {
        *g = phase.to_string();
    }
}

pub(crate) fn store_pairable_pin_now(pin: &str) {
    if let Ok(mut g) = PAIRABLE_PIN.lock() {
        *g = Some(pin.to_string());
    }
}
static PAIRABLE_MDNS_ID: Lazy<Mutex<String>> = Lazy::new(|| Mutex::new(String::new()));
static PAIRABLE_MDNS_AUTH: Lazy<Mutex<String>> = Lazy::new(|| Mutex::new(String::new()));
static PAIRABLE_MDNS_VER: Lazy<Mutex<String>> = Lazy::new(|| Mutex::new(String::new()));
static RP_LOOPBACK_PAIR_BUSY: AtomicBool = AtomicBool::new(false);
static RP_LOOPBACK_PAIR_RESULT: Lazy<Mutex<Option<Result<(), String>>>> =
    Lazy::new(|| Mutex::new(None));
static RP_EXTRA_HOSTS: Lazy<Mutex<Vec<Ipv4Addr>>> = Lazy::new(|| Mutex::new(Vec::new()));
static LOCKDOWN_HOST: Lazy<RwLock<Ipv4Addr>> =
    Lazy::new(|| RwLock::new(Ipv4Addr::new(10, 7, 0, 1)));
static MB2_CANCEL: AtomicBool = AtomicBool::new(false);
static PAIRING_LOAD_SUMMARY: Lazy<Mutex<String>> = Lazy::new(|| Mutex::new(String::new()));
/// Embedded for `strings libminimuxer.a | grep` and session-gate error text.
const LOOPBACK_SESSION_NOT_ACCEPTED: &str = "loopback session not accepted";
#[used]
static MINIMUXER_GET_UDID_MARKER: &[u8] = b"minimuxer_get_udid";

const AUTO_PAIR_PENDING: i32 = 10;
/// Classic lockdownd :62078 self-pair is blocked on iOS 26.4+ loopback (ECONNRESET / socket io).
pub const LOCKDOWN_LOOPBACK_BLOCKED: i32 = 11;
/// Pairable-host listener running; waiting for Settings → Developer Mode → pair-to-host.
pub const RP_PAIRABLE_HOST_PENDING: i32 = 12;
/// Loopback RPPairing client pairing needs a 6-digit PIN from the user.
pub const RP_PIN_REQUIRED: i32 = 13;

fn format_idevice_error(e: &IdeviceError) -> String {
    match e {
        IdeviceError::Socket(io) => {
            let kind = io.kind();
            if kind == std::io::ErrorKind::TimedOut || io.raw_os_error() == Some(60) {
                format!(
                    "lockdownd timed out ({io}) — VPN up but plist not accepted on loopback (Re-push merged USB pairing from Kratius Hidden V3.4 Windows; production Hide iOS 27.2+)"
                )
            } else if kind == std::io::ErrorKind::BrokenPipe || io.raw_os_error() == Some(32) {
                format!(
                    "lockdownd closed connection ({io}) — plist rejected on SSL at 10.7.0.1 (legacy iOS often broken-pipe; Re-push with export health udid_match=True; full Hide iOS 27.2+)"
                )
            } else {
                format!("device socket io failed ({io})")
            }
        }
        IdeviceError::InternalError(msg) => format!("internal error: {msg}"),
        _ => e.to_string(),
    }
}

/// TCP to loopback lockdownd before a pairing record exists (pair handshake only).
#[derive(Debug)]
struct LoopbackTcpProvider {
    addr: IpAddr,
    label: String,
}

impl IdeviceProvider for LoopbackTcpProvider {
    fn connect(
        &self,
        port: u16,
    ) -> Pin<Box<dyn Future<Output = Result<Idevice, IdeviceError>> + Send>> {
        let addr = self.addr;
        let label = self.label.clone();
        Box::pin(async move {
            let socket_addr = SocketAddr::new(addr, port);
            let stream = TcpStream::connect(socket_addr).await?;
            Ok(Idevice::new(Box::new(stream), label))
        })
    }

    fn label(&self) -> &str {
        &self.label
    }

    fn get_pairing_file(
        &self,
    ) -> Pin<Box<dyn Future<Output = Result<PairingFile, IdeviceError>> + Send>> {
        Box::pin(async move { Err(IdeviceError::NoEstablishedConnection) })
    }
}

/// Utun local 10.7.1.x is this phone; lockdownd sits on the tunnel peer (usually 10.7.0.1).
fn normalize_lockdown_peer(host: Ipv4Addr) -> Ipv4Addr {
    let o = host.octets();
    if o[0] == 10 && o[1] == 7 && o[2] == 1 {
        return Ipv4Addr::new(10, 7, 0, 1);
    }
    host
}

fn lockdown_loopback_hosts() -> Vec<Ipv4Addr> {
    let candidates = [
        Ipv4Addr::new(10, 7, 0, 1),
        normalize_lockdown_peer(lockdown_addr()),
        Ipv4Addr::new(10, 7, 1, 2),
        Ipv4Addr::new(10, 7, 1, 1),
    ];
    let mut hosts = Vec::new();
    for h in candidates {
        if !hosts.contains(&h) {
            hosts.push(h);
        }
    }
    hosts
}

fn store_lockdown_host(host: Ipv4Addr) {
    let host = normalize_lockdown_peer(host);
    if let Ok(mut slot) = LOCKDOWN_HOST.write() {
        *slot = host;
    }
    usbmux_loopback::set_lockdown_peer(host);
}

fn lockdown_addr() -> Ipv4Addr {
    LOCKDOWN_HOST
        .read()
        .map(|g| *g)
        .unwrap_or_else(|_| Ipv4Addr::new(10, 7, 0, 1))
}

async fn pair_lockdown_to_path(save_path: &Path) -> Result<PairingFile, IdeviceError> {
    let host_id = Uuid::new_v4().to_string().to_uppercase();
    let system_buid = Uuid::new_v4().to_string().to_uppercase();

    let mut last_err = IdeviceError::DeviceNotFound;
    let mut saw_socket_reset = false;
    for host in lockdown_loopback_hosts() {
        let provider = LoopbackTcpProvider {
            addr: IpAddr::V4(host),
            label: "kratius-autopair".to_string(),
        };

        let mut lockdown = match LockdownClient::connect(&provider).await {
            Ok(c) => c,
            Err(e) => {
                last_err = e;
                continue;
            }
        };

        match lockdown
            .pair(
                host_id.clone(),
                system_buid.clone(),
                Some("Kratius Hidden"),
            )
            .await
        {
            Ok(mut pairing_file) => {
                if let Ok(udid_val) = lockdown.get_value(Some("UniqueDeviceID"), None).await {
                    if let Some(udid) = udid_val.as_string() {
                        pairing_file.udid = Some(udid.to_string());
                    }
                }

                lockdown.start_session(&pairing_file).await?;

                if let Some(parent) = save_path.parent() {
                    fs::create_dir_all(parent)?;
                }
                let bytes = pairing_file.clone().serialize()?;
                fs::write(save_path, bytes)?;

                store_lockdown_host(host);
                if let Ok(mut slot) = ACTIVE_PAIRING.write() {
                    *slot = Some(pairing_file.clone());
                }
                let _ = enable_wireless_lockdown(&pairing_file).await;
                return Ok(pairing_file);
            }
            Err(IdeviceError::PairingDialogResponsePending) => {
                return Err(IdeviceError::PairingDialogResponsePending);
            }
            Err(e) => {
                if matches!(e, IdeviceError::Socket(_)) {
                    saw_socket_reset = true;
                }
                last_err = e;
            }
        }
    }

    if saw_socket_reset {
        Err(IdeviceError::Socket(std::io::Error::new(
            std::io::ErrorKind::ConnectionReset,
            "lockdownd loopback pairing blocked (iOS 26.4+)",
        )))
    } else {
        Err(last_err)
    }
}

fn rp_host_candidates() -> Vec<Ipv4Addr> {
    let mut hosts = vec![lockdown_addr()];
    if let Ok(extra) = RP_EXTRA_HOSTS.lock() {
        for h in extra.iter() {
            if !hosts.contains(h) {
                hosts.push(*h);
            }
        }
    }
    hosts
}

/// Wi‑Fi / LAN first — on-device restore must reach local `remotepairingd`, not VPN-only loopback.
fn rp_rsd_host_candidates() -> Vec<Ipv4Addr> {
    let mut hosts = Vec::new();
    if let Ok(extra) = RP_EXTRA_HOSTS.lock() {
        for h in extra.iter() {
            if !hosts.contains(h) {
                hosts.push(*h);
            }
        }
    }
    #[cfg(target_os = "ios")]
    {
        let localhost = Ipv4Addr::LOCALHOST;
        if !hosts.contains(&localhost) {
            hosts.push(localhost);
        }
    }
    let ld = lockdown_addr();
    if !hosts.contains(&ld) {
        hosts.push(ld);
    }
    hosts
}

fn try_rp_or_lockdown_blocked(save_path: &Path) -> i32 {
    let hosts = rp_host_candidates();
    let host_list = hosts
        .iter()
        .map(|h| h.to_string())
        .collect::<Vec<_>>()
        .join(", ");
    set_last_error(format!("Trying RPPairing on: {host_list}…"));
    match RUNTIME.block_on(rppairing::pair_client_hosts_pinless(&hosts, save_path)) {
        Ok(()) => match rppairing::read_rp_pairing_file(save_path) {
            Ok(rp) => {
                store_rp_pairing(rp);
                set_last_error("");
                0
            }
            Err(e) => {
                set_last_error(format!("RPPairing saved but unreadable: {e}"));
                LOCKDOWN_LOOPBACK_BLOCKED
            }
        },
        Err(IdeviceError::DeviceNotFound) => {
            set_last_error(
                "Use iOS 27.2+: wireless Pair with host (Hide — Local Network — Settings → Developer Mode → Pair with host → Kratius Hidden). Legacy: Re-push USB pairing from Kratius Hidden V3.4 Windows."
                    .to_string(),
            );
            LOCKDOWN_LOOPBACK_BLOCKED
        }
        Err(e) => {
            set_last_error(format!(
                "RPPairing failed on all hosts ({}). Enable Wi‑Fi debugging in Developer Mode or pair once over USB.",
                format_idevice_error(&e)
            ));
            LOCKDOWN_LOOPBACK_BLOCKED
        }
    }
}

static RUNTIME: Lazy<Runtime> = Lazy::new(|| {
    runtime::Builder::new_multi_thread()
        .enable_io()
        .enable_time()
        .build()
        .expect("failed to build tokio runtime")
});

fn set_last_error(msg: impl Into<String>) {
    if let Ok(mut g) = LAST_ERROR.lock() {
        *g = msg.into();
    }
}

const WIRELESS_LOCKDOWN_DOMAIN: &str = "com.apple.mobile.wireless_lockdown";
const LOCKDOWN_CONNECT_TIMEOUT: Duration = Duration::from_secs(12);

async fn verify_lockdown_start_session(pairing: &PairingFile) -> bool {
    for host in lockdown_loopback_hosts() {
        let provider = TcpProvider {
            addr: IpAddr::V4(host),
            scope_id: None,
            pairing_file: pairing.clone(),
            label: "kratius-sidecar-verify".to_string(),
        };
        let connect_fut = LockdownClient::connect(&provider);
        let Ok(Ok(mut lockdown)) = tokio::time::timeout(LOCKDOWN_CONNECT_TIMEOUT, connect_fut).await
        else {
            continue;
        };
        if lockdown.start_session(pairing).await.is_ok() {
            return true;
        }
    }
    false
}

async fn enable_wireless_lockdown(pairing: &PairingFile) -> Result<(), IdeviceError> {
    let mut last_err = IdeviceError::DeviceNotFound;
    for host in lockdown_loopback_hosts() {
        let provider = TcpProvider {
            addr: IpAddr::V4(host),
            scope_id: None,
            pairing_file: pairing.clone(),
            label: format!("kratius-wifi-{host}"),
        };
        let connect_fut = LockdownClient::connect(&provider);
        match tokio::time::timeout(LOCKDOWN_CONNECT_TIMEOUT, connect_fut).await {
            Ok(Ok(mut lockdown)) => {
                if lockdown.start_session(pairing).await.is_err() {
                    continue;
                }
                if lockdown
                    .set_value(
                        "EnableWifiDebugging",
                        Value::Boolean(true),
                        Some(WIRELESS_LOCKDOWN_DOMAIN),
                    )
                    .await
                    .is_ok()
                {
                    store_lockdown_host(host);
                    return Ok(());
                }
            }
            Ok(Err(e)) => last_err = e,
            Err(_) => {
                last_err = IdeviceError::InternalError(format!(
                    "lockdown connect timeout on {host}"
                ));
            }
        }
    }
    Err(last_err)
}

fn pairing_plist_bytes_for_usbmux(path: &Path, pairing: &PairingFile) -> Option<Vec<u8>> {
    let bytes = fs::read(path).ok()?;
    let mut dict: Dictionary = plist::from_bytes(&bytes).ok()?;
    let has_udid = dict
        .get("UDID")
        .and_then(|v| v.as_string())
        .is_some_and(|s| !s.is_empty());
    if !has_udid {
        let udid = pairing.udid.as_ref().filter(|s| !s.is_empty())?;
        dict.insert("UDID".into(), udid.clone().into());
    }
    let mut buf = Vec::new();
    plist::to_writer_xml(&mut buf, &dict).ok()?;
    Some(buf)
}

fn lockdown_plist_path_for_usbmux(main: &Path) -> std::path::PathBuf {
    let side = lockdown_sidecar_path(main);
    if side.exists() {
        if let Ok(b) = fs::read(&side) {
            if plist_bytes_look_like_lockdown(&b) {
                return side;
            }
        }
    }
    main.to_path_buf()
}

fn maybe_start_usbmux_loopback(pairing_path: &Path) {
    let pairing = match ACTIVE_PAIRING.read() {
        Ok(g) => g.clone(),
        Err(_) => None,
    };
    let Some(pairing) = pairing else {
        return;
    };
    let plist_path = lockdown_plist_path_for_usbmux(pairing_path);
    let Some(bytes) = pairing_plist_bytes_for_usbmux(&plist_path, &pairing) else {
        return;
    };
    if !usbmux_loopback::ensure_started(&bytes, lockdown_addr()) {
        set_last_error("usbmux loopback not started (pairing plist missing UDID)");
    }
}

fn usbmux_loopback_addr() -> UsbmuxdAddr {
    UsbmuxdAddr::TcpSocket(SocketAddr::V4(SocketAddrV4::new(
        Ipv4Addr::new(127, 0, 0, 1),
        27015,
    )))
}

async fn connect_mb2_usbmux(udid: &str) -> Result<MobileBackup2Client, IdeviceError> {
    let addr = usbmux_loopback_addr();
    let mut uc = addr.connect(0).await?;
    let devices = match tokio::time::timeout(LOCKDOWN_CONNECT_TIMEOUT, uc.get_devices()).await {
        Ok(Ok(d)) => d,
        Ok(Err(e)) => return Err(e),
        Err(_) => {
            return Err(IdeviceError::InternalError(
                "usbmux ListDevices timeout".into(),
            ));
        }
    };
    let dev = devices
        .into_iter()
        .find(|d| d.udid == udid)
        .ok_or(IdeviceError::DeviceNotFound)?;
    let provider = dev.to_provider(addr, "kratius-usbmux-mb2");
    match tokio::time::timeout(LOCKDOWN_CONNECT_TIMEOUT, MobileBackup2Client::connect(&provider))
        .await
    {
        Ok(Ok(mb2)) => Ok(mb2),
        Ok(Err(e)) => Err(e),
        Err(_) => Err(IdeviceError::InternalError(
            "usbmux MobileBackup2 connect timeout".into(),
        )),
    }
}

async fn connect_mb2_loopback(pairing: &PairingFile) -> Result<MobileBackup2Client, IdeviceError> {
    let hosts = lockdown_loopback_hosts();
    let mut last_err = IdeviceError::DeviceNotFound;
    for host in hosts {
        let provider = TcpProvider {
            addr: IpAddr::V4(host),
            scope_id: None,
            pairing_file: pairing.clone(),
            label: format!("kratius-mb2-{host}"),
        };
        let connect_fut = MobileBackup2Client::connect(&provider);
        match tokio::time::timeout(LOCKDOWN_CONNECT_TIMEOUT, connect_fut).await {
            Ok(Ok(mb2)) => {
                store_lockdown_host(host);
                return Ok(mb2);
            }
            Ok(Err(e)) => last_err = e,
            Err(_) => {
                last_err = IdeviceError::InternalError(format!(
                    "MobileBackup2 connect timeout on {host}"
                ));
            }
        }
    }
    Err(last_err)
}

fn mask_udid_tail(udid: Option<&str>) -> String {
    match udid.filter(|s| !s.is_empty()) {
        Some(u) if u.len() > 8 => format!("…{}", &u[u.len() - 8..]),
        Some(u) => format!("…{u}"),
        None => "—".into(),
    }
}

fn refresh_pairing_load_summary(main_path: &Path) {
    let udid_in_file = fs::read(main_path)
        .ok()
        .and_then(|b| plist::from_bytes::<Dictionary>(&b).ok())
        .and_then(|d| {
            d.get("UDID")
                .and_then(|v| v.as_string())
                .map(|s| s.trim().to_string())
                .filter(|s| !s.is_empty())
        });
    let has_ld = active_has_lockdown_pairing();
    let has_rp = active_uses_remote_pairing();
    let summary = format!(
        "lockdown={has_ld} rp={has_rp} udid_in_file={} udid={}",
        udid_in_file.is_some(),
        mask_udid_tail(udid_in_file.as_deref())
    );
    if let Ok(mut g) = PAIRING_LOAD_SUMMARY.lock() {
        *g = summary;
    }
}

fn pairing_load_summary_line() -> String {
    PAIRING_LOAD_SUMMARY
        .lock()
        .map(|g| g.clone())
        .unwrap_or_else(|_| "lockdown=false rp=false udid_in_file=false udid=—".into())
}

fn plist_bytes_look_like_lockdown(bytes: &[u8]) -> bool {
    let s = String::from_utf8_lossy(bytes);
    s.contains("HostCertificate") || s.contains("HostID") || s.contains("RootCertificate")
}

fn load_pairing_records_from_path(path: &Path) {
    let bytes = fs::read(path).ok();
    if let Some(rp) = load_rp_from_path(path) {
        store_rp_pairing(rp);
    }
    if let Some(ref b) = bytes {
        if plist_bytes_look_like_lockdown(b) {
            if let Ok(p) = PairingFile::read_from_file(path) {
                store_lockdown_sidecar(p);
            }
        }
    }
    // Never overlay sidecar when main file already has lockdown material — that splits
    // lockdown (sidecar) from RP (main) and lockdownd rejects the session on loopback.
    let main_has_lockdown = bytes
        .as_ref()
        .map(|b| plist_bytes_look_like_lockdown(b))
        .unwrap_or(false);
    if !main_has_lockdown {
        try_load_lockdown_sidecar(path);
    }
    refresh_pairing_load_summary(path);
}

fn load_rp_from_path(path: &Path) -> Option<RpPairingFile> {
    rppairing::read_rp_pairing_file(path).ok()
}

fn store_rp_pairing(rp: RpPairingFile) {
    if let Ok(mut slot) = ACTIVE_RP_PAIRING.write() {
        *slot = Some(rp);
    }
}

fn store_lockdown_pairing(pairing: PairingFile) {
    if let Ok(mut slot) = ACTIVE_PAIRING.write() {
        *slot = Some(pairing);
    }
    if let Ok(mut slot) = ACTIVE_RP_PAIRING.write() {
        *slot = None;
    }
}

fn store_lockdown_sidecar(pairing: PairingFile) {
    if let Ok(mut slot) = ACTIVE_PAIRING.write() {
        *slot = Some(pairing);
    }
}

fn lockdown_sidecar_path(main: &Path) -> PathBuf {
    main.parent()
        .unwrap_or_else(|| Path::new("."))
        .join("pairingfile.lockdown.mobiledevicepairing")
}

fn try_load_lockdown_sidecar(main: &Path) {
    let side = lockdown_sidecar_path(main);
    if !side.exists() {
        return;
    }
    match PairingFile::read_from_file(&side) {
        Ok(p) => store_lockdown_sidecar(p),
        Err(e) => set_last_error(format!(
            "lockdown sidecar unreadable ({}): {e}",
            side.display()
        )),
    }
}

fn active_has_lockdown_pairing() -> bool {
    ACTIVE_PAIRING
        .read()
        .map(|g| g.is_some())
        .unwrap_or(false)
}

fn active_uses_remote_pairing() -> bool {
    ACTIVE_RP_PAIRING
        .read()
        .map(|g| g.is_some())
        .unwrap_or(false)
}

fn make_provider() -> Result<(TcpProvider, PairingFile), String> {
    let pairing = ACTIVE_PAIRING
        .read()
        .map_err(|_| "pairing lock poisoned".to_string())?
        .clone()
        .ok_or_else(|| "minimuxer not started: no pairing file loaded".to_string())?;

    let provider = TcpProvider {
        addr: IpAddr::V4(lockdown_addr()),
        scope_id: None,
        pairing_file: pairing.clone(),
        label: "kratius".to_string(),
    };
    Ok((provider, pairing))
}

fn read_source_udid(backup_root: &Path) -> Option<String> {
    let info_val = Value::from_file(backup_root.join("Info.plist")).ok()?;
    let dict = info_val.as_dictionary()?;
    dict.get("Unique Identifier")
        .and_then(|v| v.as_string())
        .map(|s| s.to_string())
        .filter(|s| !s.is_empty())
}

#[no_mangle]
pub extern "C" fn minimuxer_version() -> *const c_char {
    concat!(
        "minimuxer-idevice ",
        env!("CARGO_PKG_VERSION"),
        " ios26-27-hidden-mb2-2025-12\0"
    )
    .as_ptr() as *const c_char
}

#[no_mangle]
pub extern "C" fn minimuxer_set_lockdown_host(host: *const c_char) -> i32 {
    if host.is_null() {
        set_last_error("minimuxer_set_lockdown_host: null host");
        return 1;
    }
    let s = match unsafe { CStr::from_ptr(host) }.to_str() {
        Ok(s) => s.trim(),
        Err(e) => {
            set_last_error(format!("invalid host utf8: {e}"));
            return 2;
        }
    };
    let addr: Ipv4Addr = match s.parse() {
        Ok(a) => a,
        Err(e) => {
            set_last_error(format!("invalid lockdown host '{s}': {e}"));
            return 3;
        }
    };
    store_lockdown_host(addr);
    set_last_error("");
    0
}

/// Copy lockdown keys from a merged PC plist into `pairingfile.lockdown.mobiledevicepairing` before wireless Pair-with-host.
#[no_mangle]
pub extern "C" fn minimuxer_preserve_lockdown_sidecar_from_main(main_path: *const c_char) -> i32 {
    if main_path.is_null() {
        set_last_error("minimuxer_preserve_lockdown_sidecar_from_main: null path");
        return 1;
    }
    let path = match unsafe { CStr::from_ptr(main_path) }.to_str() {
        Ok(s) => Path::new(s),
        Err(e) => {
            set_last_error(format!("invalid main path utf8: {e}"));
            return 2;
        }
    };
    let bytes = match fs::read(path) {
        Ok(b) => b,
        Err(e) => {
            set_last_error(format!("read main pairing: {e}"));
            return 3;
        }
    };
    if !plist_bytes_look_like_lockdown(&bytes) {
        set_last_error("main pairing has no lockdown keys to preserve");
        return 4;
    }
    let side = lockdown_sidecar_path(path);
    if let Err(e) = fs::write(&side, &bytes) {
        set_last_error(format!("write lockdown sidecar: {e}"));
        return 5;
    }
    set_last_error("");
    0
}

/// After iOS 27 **Pair with host**, main plist is RP-only — write lockdown material to the sidecar.
#[no_mangle]
pub extern "C" fn minimuxer_lockdown_sidecar_autopair(main_path: *const c_char) -> i32 {
    if main_path.is_null() {
        set_last_error("minimuxer_lockdown_sidecar_autopair: null path");
        return 1;
    }
    let path = match unsafe { CStr::from_ptr(main_path) }.to_str() {
        Ok(s) => Path::new(s),
        Err(e) => {
            set_last_error(format!("invalid main path utf8: {e}"));
            return 2;
        }
    };
    load_pairing_records_from_path(path);
    let side = lockdown_sidecar_path(path);
    if side.exists() {
        if let Ok(p) = PairingFile::read_from_file(&side) {
            let ok = RUNTIME.block_on(verify_lockdown_start_session(&p));
            if ok {
                store_lockdown_sidecar(p);
                refresh_pairing_load_summary(path);
                set_last_error("");
                return 0;
            }
            let _ = fs::remove_file(&side);
            set_last_error(
                "removed stale lockdown sidecar (PC/USB export cannot StartSession on loopback) — re-pairing on-device…",
            );
        }
    }
    if !active_uses_remote_pairing() {
        set_last_error("wireless RP pairing missing — complete Pair with host first");
        return 4;
    }
    let result = RUNTIME.block_on(pair_lockdown_to_path(&side));
    match result {
        Ok(p) => {
            store_lockdown_sidecar(p);
            refresh_pairing_load_summary(path);
            set_last_error("");
            0
        }
        Err(IdeviceError::PairingDialogResponsePending) => {
            set_last_error(
                "Lockdown trust pending — approve Settings → Developer Mode → Other Devices if shown",
            );
            AUTO_PAIR_PENDING
        }
        Err(e) => {
            set_last_error(format!(
                "lockdown sidecar pair failed: {}",
                format_idevice_error(&e)
            ));
            3
        }
    }
}

#[no_mangle]
pub extern "C" fn minimuxer_auto_pair(save_path: *const c_char) -> i32 {
    if save_path.is_null() {
        set_last_error("minimuxer_auto_pair: null save_path");
        return 1;
    }
    let path = match unsafe { CStr::from_ptr(save_path) }.to_str() {
        Ok(s) => s,
        Err(e) => {
            set_last_error(format!("invalid save path utf8: {e}"));
            return 2;
        }
    };

    let save = PathBuf::from(path);
    if save.exists() {
        if let Some(rp) = load_rp_from_path(&save) {
            store_rp_pairing(rp);
            set_last_error("");
            return 0;
        }
        match PairingFile::read_from_file(&save) {
            Ok(p) => {
                store_lockdown_pairing(p.clone());
                let _ = RUNTIME.block_on(enable_wireless_lockdown(&p));
                set_last_error("");
                return 0;
            }
            Err(e) => {
                set_last_error(format!(
                    "replacing invalid pairing file ({e}); re-running on-device self-pair"
                ));
                let _ = fs::remove_file(&save);
            }
        }
    }

    let result = RUNTIME.block_on(pair_lockdown_to_path(&save));
    match result {
        Ok(_) => {
            set_last_error("");
            0
        }
        Err(IdeviceError::PairingDialogResponsePending) => {
            set_last_error(
                "Pairing trust pending — approve in Settings → Privacy & Security → Developer Mode → Other Devices",
            );
            AUTO_PAIR_PENDING
        }
            Err(e) => {
                set_last_error(format!("auto pair failed: {}", format_idevice_error(&e)));
                if matches!(e, IdeviceError::Socket(_)) {
                    return try_rp_or_lockdown_blocked(&save);
                }
                3
            }
    }
}

#[no_mangle]
pub extern "C" fn minimuxer_start_with_paths(
    pairing_path: *const c_char,
    _log_dir: *const c_char,
) -> i32 {
    if pairing_path.is_null() {
        set_last_error("minimuxer_start_with_paths: null pairing_path");
        return 1;
    }
    let path = match unsafe { CStr::from_ptr(pairing_path) }.to_str() {
        Ok(s) => s,
        Err(e) => {
            set_last_error(format!("invalid pairing path utf8: {e}"));
            return 2;
        }
    };

    let pairing_path = Path::new(path);
    if pairing_path.exists() {
        load_pairing_records_from_path(pairing_path);
        if active_has_lockdown_pairing() || active_uses_remote_pairing() {
            maybe_start_usbmux_loopback(pairing_path);
            set_last_error("");
            return 0;
        }
    }

    // No usable pairing file: skip classic lockdownd Pair on 10.7.0.1:62078 (blocked iOS 26.4+).
    if !pairing_path.exists() {
        set_last_error("No pairing file — using RPPairing on 10.7.0.1 (not lockdownd :62078)…");
        return try_rp_or_lockdown_blocked(pairing_path);
    }

    let pairing = if pairing_path.exists() {
        match PairingFile::read_from_file(pairing_path) {
            Ok(p) => p,
            Err(e) => {
                set_last_error(format!(
                    "stored pairing file unreadable ({e}); deleting and self-pairing again"
                ));
                let _ = fs::remove_file(pairing_path);
                match RUNTIME.block_on(pair_lockdown_to_path(pairing_path)) {
                    Ok(p) => p,
                    Err(IdeviceError::PairingDialogResponsePending) => {
                        set_last_error(
                            "self-pair in progress — approve Settings → Developer Mode → Other Devices",
                        );
                        return AUTO_PAIR_PENDING;
                    }
                    Err(e2) => {
                        if matches!(e2, IdeviceError::Socket(_)) {
                            return try_rp_or_lockdown_blocked(pairing_path);
                        }
                        set_last_error(format!(
                            "auto pair before start failed: {}",
                            format_idevice_error(&e2)
                        ));
                        return 4;
                    }
                }
            }
        }
    } else {
        match RUNTIME.block_on(pair_lockdown_to_path(pairing_path)) {
            Ok(p) => p,
            Err(IdeviceError::PairingDialogResponsePending) => {
                set_last_error("pairing file missing; approve trust prompt then retry");
                return AUTO_PAIR_PENDING;
            }
            Err(e) => {
                if matches!(e, IdeviceError::Socket(_)) {
                    return try_rp_or_lockdown_blocked(pairing_path);
                }
                set_last_error(format!(
                    "auto pair before start failed: {}",
                    format_idevice_error(&e)
                ));
                return 4;
            }
        }
    };

    store_lockdown_pairing(pairing.clone());
    maybe_start_usbmux_loopback(pairing_path);

    if let Err(e) = RUNTIME.block_on(enable_wireless_lockdown(&pairing)) {
        set_last_error(format!("minimuxer ready; wireless lockdown not enabled: {e}"));
    } else {
        set_last_error("");
    }
    0
}

#[no_mangle]
pub extern "C" fn minimuxer_enable_wireless_lockdown() -> i32 {
    let pairing = match ACTIVE_PAIRING.read() {
        Ok(guard) => match guard.clone() {
            Some(p) => p,
            None => {
                set_last_error("no pairing loaded; start minimuxer first");
                return 1;
            }
        },
        Err(_) => {
            set_last_error("pairing lock poisoned");
            return 2;
        }
    };

    match RUNTIME.block_on(enable_wireless_lockdown(&pairing)) {
        Ok(()) => {
            set_last_error("");
            0
        }
        Err(e) => {
            set_last_error(format!("EnableWifiDebugging failed: {e}"));
            3
        }
    }
}

#[no_mangle]
pub extern "C" fn minimuxer_stop() {
    MB2_CANCEL.store(true, Ordering::SeqCst);
    if let Ok(mut slot) = ACTIVE_PAIRING.write() {
        *slot = None;
    }
    if let Ok(mut slot) = ACTIVE_RP_PAIRING.write() {
        *slot = None;
    }
}

#[no_mangle]
pub extern "C" fn minimuxer_mb2_cancel() {
    MB2_CANCEL.store(true, Ordering::SeqCst);
}

#[no_mangle]
pub extern "C" fn minimuxer_cancel_restore() {
    MB2_CANCEL.store(true, Ordering::SeqCst);
}

#[no_mangle]
pub extern "C" fn minimuxer_last_error() -> *const c_char {
    thread_local! {
        static LAST_ERROR_BUF: RefCell<CString> = RefCell::new(CString::new("").unwrap());
    }
    let msg = LAST_ERROR.lock().map(|g| g.clone()).unwrap_or_default();
    let c = CString::new(msg).unwrap_or_else(|_| CString::new("invalid error string").unwrap());
    LAST_ERROR_BUF.with(|buf| {
        let mut slot = buf.borrow_mut();
        *slot = c;
        slot.as_ptr()
    })
}

/// Summary after loading pairing file: `lockdown=… rp=… udid_in_file=… udid=…`.
#[no_mangle]
pub extern "C" fn minimuxer_pairing_status() -> *const c_char {
    thread_local! {
        static STATUS_BUF: RefCell<CString> = RefCell::new(CString::new("").unwrap());
    }
    let s = pairing_load_summary_line();
    let c = CString::new(s).unwrap_or_else(|_| CString::new("").unwrap());
    STATUS_BUF.with(|buf| {
        let mut slot = buf.borrow_mut();
        *slot = c;
        slot.as_ptr()
    })
}

async fn probe_rp_rsd_path(rp: &RpPairingFile) -> Result<(), String> {
    let hosts = rp_rsd_host_candidates();
    let host_list = hosts
        .iter()
        .map(|h| h.to_string())
        .collect::<Vec<_>>()
        .join(", ");
    // iOS 26.4+ loopback: lockdown StartSession often broken-pipe; direct RPPairing/RSD first (SideInstaller / pymobiledevice3 --remotepairing).
    match rppairing::open_rsd_mb2_hosts(&hosts, rp).await {
        Ok((_handle, _handshake, mut mb2)) => {
            let _ = mb2.disconnect().await;
            return Ok(());
        }
        Err(e) => {
            let direct = format!("RPPairing/RSD direct on [{host_list}]: {}", format_idevice_error(&e));
            let lockdown = ACTIVE_PAIRING
                .read()
                .map_err(|_| "pairing lock poisoned".to_string())?
                .clone();
            let Some(ref ld) = lockdown else {
                return Err(direct);
            };
            if !verify_lockdown_start_session(ld).await {
                return Err(format!(
                    "{direct} (lockdown loopback not accepted — expected on iOS 26.4+)"
                ));
            }
            let ldb_hosts = lockdown_loopback_hosts();
            let ldb_list = ldb_hosts
                .iter()
                .map(|h| h.to_string())
                .collect::<Vec<_>>()
                .join(", ");
            match rppairing::open_rsd_mb2_via_lockdown_control_hosts(&ldb_hosts, ld, rp).await {
                Ok((_handle, _handshake, mut mb2)) => {
                    let _ = mb2.disconnect().await;
                    Ok(())
                }
                Err(e2) => Err(format!(
                    "{direct}; RSD via lockdown bridge on [{ldb_list}]: {}",
                    format_idevice_error(&e2)
                )),
            }
        }
    }
}

/// Can MobileBackup2 connect via Remote Pairing / RSD (wireless Pair-with-host, no lockdown loopback).
#[no_mangle]
pub extern "C" fn minimuxer_probe_rp_restore_ready() -> i32 {
    let res = RUNTIME.block_on(async {
        let rp = ACTIVE_RP_PAIRING
            .read()
            .map_err(|_| "rp pairing lock poisoned".to_string())?
            .clone()
            .ok_or_else(|| "no wireless RP pairing loaded".to_string())?;
        probe_rp_rsd_path(&rp).await
    });
    match res {
        Ok(()) => {
            set_last_error("");
            0
        }
        Err(e) => {
            set_last_error(e);
            3
        }
    }
}

/// Quick check: TCP + lockdownd `StartSession` on loopback (surfaces real pairing errors in `minimuxer_last_error`).
#[no_mangle]
pub extern "C" fn minimuxer_probe_lockdown_session() -> i32 {
    let res = RUNTIME.block_on(async {
        let (provider, pairing) = make_provider().map_err(|e| e)?;
        let connect_fut = LockdownClient::connect(&provider);
        let mut lockdown = match tokio::time::timeout(LOCKDOWN_CONNECT_TIMEOUT, connect_fut).await {
            Ok(Ok(client)) => client,
            Ok(Err(e)) => return Err(format!("lockdown connect: {}", format_idevice_error(&e))),
            Err(_) => {
                return Err(format!(
                    "lockdown connect: lockdownd timed out ({})",
                    LOCKDOWN_CONNECT_TIMEOUT.as_secs()
                ));
            }
        };
        lockdown
            .start_session(&pairing)
            .await
            .map_err(|e| format!("StartSession: {}", format_idevice_error(&e)))?;
        lockdown
            .get_value(Some("UniqueDeviceID"), None)
            .await
            .map_err(|e| format!("UniqueDeviceID: {}", format_idevice_error(&e)))
    });
    match res {
        Ok(_) => {
            set_last_error("");
            0
        }
        Err(e) => {
            set_last_error(format!("{LOOPBACK_SESSION_NOT_ACCEPTED}: {e}"));
            3
        }
    }
}

fn fetch_lockdown_unique_device_id() -> String {
    RUNTIME
        .block_on(async {
            let (provider, pairing) = make_provider().ok()?;
            let mut lockdown = LockdownClient::connect(&provider).await.ok()?;
            lockdown.start_session(&pairing).await.ok()?;
            let val = lockdown
                .get_value(Some("UniqueDeviceID"), None)
                .await
                .ok()?;
            val.as_string()
                .map(|s| s.trim().to_string())
                .filter(|s| !s.is_empty())
        })
        .unwrap_or_default()
}

/// `UniqueDeviceID` from lockdownd after `StartSession` on loopback (empty if session not accepted).
#[no_mangle]
pub extern "C" fn minimuxer_get_udid() -> *const c_char {
    thread_local! {
        static UDID_BUF: RefCell<CString> = RefCell::new(CString::new("").unwrap());
    }

    let udid = fetch_lockdown_unique_device_id();
    if udid.is_empty() {
        set_last_error(format!(
            "{LOOPBACK_SESSION_NOT_ACCEPTED} — minimuxer_get_udid empty (iOS 27.2+ Pair with host, or Windows Re-push USB pairing)"
        ));
    }

    let c = CString::new(udid).unwrap_or_else(|_| CString::new("").unwrap());
    UDID_BUF.with(|buf| {
        let mut slot = buf.borrow_mut();
        *slot = c;
        slot.as_ptr()
    })
}

#[no_mangle]
pub extern "C" fn minimuxer_get_device_udid() -> *const c_char {
    minimuxer_get_udid()
}

/// Fetch the device's real hardware SerialNumber from lockdownd over the loopback tunnel (10.7.0.1:62078).
#[no_mangle]
pub extern "C" fn minimuxer_get_serial() -> *const c_char {
    thread_local! {
        static SERIAL_BUF: RefCell<CString> = RefCell::new(CString::new("").unwrap());
    }

    let serial = RUNTIME
        .block_on(async {
            let (provider, pairing) = make_provider().ok()?;
            let mut lockdown = LockdownClient::connect(&provider).await.ok()?;
            lockdown.start_session(&pairing).await.ok()?;
            let val = lockdown.get_value(Some("SerialNumber"), None).await.ok()?;
            val.as_string()
                .map(|s| s.trim().to_string())
                .filter(|s| !s.is_empty())
        })
        .unwrap_or_default();

    let c = CString::new(serial).unwrap_or_else(|_| CString::new("").unwrap());
    SERIAL_BUF.with(|buf| {
        let mut slot = buf.borrow_mut();
        *slot = c;
        slot.as_ptr()
    })
}

#[no_mangle]
pub extern "C" fn minimuxer_extract_zip(zip_path: *const c_char, dest_dir: *const c_char) -> i32 {
    if zip_path.is_null() || dest_dir.is_null() {
        set_last_error("minimuxer_extract_zip: null argument");
        return 1;
    }
    let zp = match unsafe { CStr::from_ptr(zip_path) }.to_str() {
        Ok(s) => s,
        Err(e) => {
            set_last_error(format!("invalid zip path utf8: {e}"));
            return 2;
        }
    };
    let dd = match unsafe { CStr::from_ptr(dest_dir) }.to_str() {
        Ok(s) => s,
        Err(e) => {
            set_last_error(format!("invalid dest dir utf8: {e}"));
            return 3;
        }
    };

    let res: Result<(), String> = (|| {
        let file = File::open(zp).map_err(|e| format!("failed to open zip {zp}: {e}"))?;
        let mut archive =
            zip::ZipArchive::new(file).map_err(|e| format!("invalid zip archive {zp}: {e}"))?;
        let dest = Path::new(dd);
        fs::create_dir_all(dest).map_err(|e| format!("failed to create dest dir {dd}: {e}"))?;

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
        Ok(())
    })();

    match res {
        Ok(()) => {
            set_last_error("");
            0
        }
        Err(e) => {
            set_last_error(e);
            4
        }
    }
}

#[no_mangle]
pub extern "C" fn minimuxer_restore_backup(backup_path: *const c_char) -> i32 {
    if backup_path.is_null() {
        set_last_error("minimuxer_restore_backup: null path");
        return 1;
    }
    let path_str = match unsafe { CStr::from_ptr(backup_path) }.to_str() {
        Ok(s) => s,
        Err(e) => {
            set_last_error(format!("invalid backup path utf8: {e}"));
            return 2;
        }
    };

    let p = Path::new(path_str);
    if !p.is_dir() {
        set_last_error(format!("backup path is not a directory: {path_str}"));
        return 3;
    }
    for req in ["Info.plist", "Manifest.plist", "Manifest.db", "Status.plist"] {
        if !p.join(req).exists() {
            set_last_error(format!("missing required backup file: {req}"));
            return 3;
        }
    }

    MB2_CANCEL.store(false, Ordering::SeqCst);
    let source_udid = read_source_udid(p);

    let res: Result<(), String> = RUNTIME.block_on(async {
        let opts = RestoreOptions::new()
            .with_reboot(true)
            .with_copy(false)
            .with_preserve_settings(true)
            .with_system_files(true)
            .with_remove_items_not_restored(false);

        let hosts = lockdown_loopback_hosts();
        let host_list = hosts
            .iter()
            .map(|h| h.to_string())
            .collect::<Vec<_>>()
            .join(", ");

        let mut attempts: Vec<String> = Vec::new();
        let lockdown_pairing = ACTIVE_PAIRING.read().ok().and_then(|g| g.clone());
        let rp_pairing = ACTIVE_RP_PAIRING.read().ok().and_then(|g| g.clone());

        let loopback_peer = lockdown_addr();
        let lockdown_session_ok = match &lockdown_pairing {
            Some(ld) => verify_lockdown_start_session(ld).await,
            None => false,
        };

        if let Some(ref rp) = rp_pairing {
            let rsd_hosts = rp_rsd_host_candidates();
            let rsd_list = rsd_hosts
                .iter()
                .map(|h| h.to_string())
                .collect::<Vec<_>>()
                .join(", ");
            match rppairing::open_rsd_mb2_hosts(&rsd_hosts, rp).await {
                Ok((_handle, _handshake, mut mb2)) => {
                    mb2.restore_from_path(p, source_udid.as_deref(), Some(opts), &FsBackupDelegate)
                        .await
                        .map_err(|e| format!("MobileBackup2 restore failed: {e}"))?;
                    let _ = mb2.disconnect().await;
                    return Ok(());
                }
                Err(e) => attempts.push(format!(
                    "RPPairing/RSD direct on [{rsd_list}]: {}",
                    format_idevice_error(&e)
                )),
            }

            if lockdown_session_ok {
                if let Some(ref lockdown) = lockdown_pairing {
                    match rppairing::open_rsd_mb2_via_lockdown_control_hosts(&hosts, lockdown, rp)
                        .await
                    {
                        Ok((_handle, _handshake, mut mb2)) => {
                            mb2.restore_from_path(
                                p,
                                source_udid.as_deref(),
                                Some(opts),
                                &FsBackupDelegate,
                            )
                            .await
                            .map_err(|e| format!("MobileBackup2 restore failed: {e}"))?;
                            let _ = mb2.disconnect().await;
                            return Ok(());
                        }
                        Err(e) => attempts.push(format!(
                            "RSD via remotepairing lockdown on [{host_list}]: {}",
                            format_idevice_error(&e)
                        )),
                    }
                }
            } else if lockdown_pairing.is_some() {
                attempts.push(
                    "lockdown loopback StartSession not accepted (iOS 26.4+ — skipped lockdown MB2 bridge)"
                        .into(),
                );
            }
        }

        if lockdown_session_ok {
            if let Some(ref pairing) = lockdown_pairing {
                if let Some(udid) = pairing.udid.as_deref().filter(|s| !s.is_empty()) {
                    match connect_mb2_usbmux(udid).await {
                        Ok(mut mb2) => {
                            mb2.restore_from_path(
                                p,
                                source_udid.as_deref(),
                                Some(opts),
                                &FsBackupDelegate,
                            )
                            .await
                            .map_err(|e| format!("MobileBackup2 restore failed: {e}"))?;
                            let _ = mb2.disconnect().await;
                            return Ok(());
                        }
                        Err(e) => attempts.push(format!(
                            "loopback usbmux MB2 (127.0.0.1:27015 → {loopback_peer}): {}",
                            format_idevice_error(&e)
                        )),
                    }
                }

                match connect_mb2_loopback(pairing).await {
                    Ok(mut mb2) => {
                        mb2.restore_from_path(p, source_udid.as_deref(), Some(opts), &FsBackupDelegate)
                            .await
                            .map_err(|e| format!("MobileBackup2 restore failed: {e}"))?;
                        let _ = mb2.disconnect().await;
                        return Ok(());
                    }
                    Err(e) => attempts.push(format!(
                        "classic lockdown MB2 on [{host_list}]: {}",
                        format_idevice_error(&e)
                    )),
                }
            }
        } else if lockdown_pairing.is_some() {
            attempts.push(
                "classic lockdown MB2 skipped (StartSession broken on VPN loopback — use Pair-with-host RP)"
                    .into(),
            );
        }

        let flags = format!("loaded: {}", pairing_load_summary_line());
        Err(format!(
            "MobileBackup2 could not connect ({flags}). {}",
            attempts.join(" | ")
        ))
    });

    match res {
        Ok(()) => {
            set_last_error("");
            0
        }
        Err(e) => {
            set_last_error(e);
            3
        }
    }
}

#[no_mangle]
pub extern "C" fn minimuxer_pairable_listen_port() -> u16 {
    PAIRABLE_LISTEN_PORT.load(Ordering::SeqCst)
}

#[no_mangle]
pub extern "C" fn minimuxer_pairable_phase() -> *const c_char {
    thread_local! {
        static PHASE_BUF: RefCell<CString> = RefCell::new(CString::new("idle").unwrap());
    }
    let s = PAIRABLE_PHASE
        .lock()
        .map(|g| g.clone())
        .unwrap_or_else(|_| "idle".into());
    let c = CString::new(s).unwrap_or_else(|_| CString::new("idle").unwrap());
    PHASE_BUF.with(|buf| {
        let mut slot = buf.borrow_mut();
        *slot = c;
        slot.as_ptr()
    })
}

#[no_mangle]
pub extern "C" fn minimuxer_pairable_pin() -> *const c_char {
    sync_pairable_pin_from_slot();
    thread_local! {
        static PIN_BUF: RefCell<CString> = RefCell::new(CString::new("").unwrap());
    }
    let pin = PAIRABLE_PIN
        .lock()
        .ok()
        .and_then(|g| g.clone())
        .unwrap_or_default();
    let c = CString::new(pin).unwrap_or_else(|_| CString::new("").unwrap());
    PIN_BUF.with(|buf| {
        let mut slot = buf.borrow_mut();
        *slot = c;
        slot.as_ptr()
    })
}

/// Listen for Settings → Developer Mode → pair-to-host; writes `save_path` on success.
#[no_mangle]
pub extern "C" fn minimuxer_pairable_host_start(save_path: *const c_char, bind_port: u16) -> i32 {
    if save_path.is_null() {
        set_last_error("minimuxer_pairable_host_start: null save_path");
        return 1;
    }
    let path = match unsafe { CStr::from_ptr(save_path) }.to_str() {
        Ok(s) => s,
        Err(e) => {
            set_last_error(format!("invalid save path utf8: {e}"));
            return 2;
        }
    };
    if PAIRABLE_HOST_BUSY.swap(true, Ordering::SeqCst) {
        set_last_error("pairable host listener already running");
        return RP_PAIRABLE_HOST_PENDING;
    }
    if let Ok(mut pin) = PAIRABLE_PIN.lock() {
        *pin = None;
    }
    if let Ok(mut slot) = PAIRABLE_PIN_SLOT.lock() {
        *slot = None;
    }
    if let Ok(mut res) = PAIRABLE_RESULT.lock() {
        *res = None;
    }
    PAIRABLE_LISTEN_PORT.store(0, Ordering::SeqCst);

    let setup = rppairing::new_pairable_host_setup();
    let mdns_id = rppairing::mdns_service_identifier(&setup);
    let mdns_auth = rppairing::mdns_auth_tag_b64(&setup);
    if let Ok(mut slot) = PAIRABLE_MDNS_ID.lock() {
        *slot = mdns_id.clone();
    }
    if let Ok(mut slot) = PAIRABLE_MDNS_AUTH.lock() {
        *slot = mdns_auth;
    }
    let ver = rppairing::pairable_wire_protocol_version(&setup).to_string();
    if let Ok(mut slot) = PAIRABLE_MDNS_VER.lock() {
        *slot = ver;
    }

    let save = PathBuf::from(path);
    let listen_port_out = std::sync::Arc::new(std::sync::atomic::AtomicU16::new(0));
    let listen_port_task = listen_port_out.clone();
    let pin_slot = std::sync::Arc::new(std::sync::Mutex::new(None));
    let pin_task = pin_slot.clone();
    if let Ok(mut live) = PAIRABLE_PIN_SLOT.lock() {
        *live = Some(pin_slot.clone());
    }

    RUNTIME.spawn(async move {
        let fut = rppairing::spawn_pairable_listener(
            save.clone(),
            bind_port,
            listen_port_task,
            pin_task,
            setup,
        );
        let outcome = fut.await;
        PAIRABLE_HOST_BUSY.store(false, Ordering::SeqCst);
        if let Ok(mut slot) = PAIRABLE_PIN.lock() {
            if let Ok(inner) = pin_slot.lock() {
                *slot = inner.clone();
            }
        }
        if outcome.is_ok() {
            if let Ok(rp) = rppairing::read_rp_pairing_file(&save) {
                store_rp_pairing(rp);
            }
        }
        if let Ok(mut res_slot) = PAIRABLE_RESULT.lock() {
            *res_slot = Some(outcome);
        }
    });

    for _ in 0..40 {
        if listen_port_out.load(Ordering::SeqCst) != 0 {
            break;
        }
        std::thread::sleep(std::time::Duration::from_millis(25));
    }
    let port = listen_port_out.load(Ordering::SeqCst);
    if port == 0 {
        PAIRABLE_HOST_BUSY.store(false, Ordering::SeqCst);
        PAIRABLE_LISTEN_PORT.store(0, Ordering::SeqCst);
        set_last_error("pairable host failed to bind a listen port");
        return 3;
    }
    if let Ok(guard) = PAIRABLE_RESULT.lock() {
        if let Some(Err(ref e)) = *guard {
            PAIRABLE_HOST_BUSY.store(false, Ordering::SeqCst);
            PAIRABLE_LISTEN_PORT.store(0, Ordering::SeqCst);
            pairable_mdns::stop();
            set_last_error(e.clone());
            return 3;
        }
    }

    #[cfg(not(target_os = "ios"))]
    {
        for _ in 0..80 {
            if pairable_mdns::is_registered() {
                break;
            }
            if let Ok(guard) = PAIRABLE_RESULT.lock() {
                if let Some(Err(ref e)) = *guard {
                    PAIRABLE_HOST_BUSY.store(false, Ordering::SeqCst);
                    PAIRABLE_LISTEN_PORT.store(0, Ordering::SeqCst);
                    pairable_mdns::stop();
                    set_last_error(e.clone());
                    return 3;
                }
            }
            std::thread::sleep(std::time::Duration::from_millis(25));
        }
        if !pairable_mdns::is_registered() {
            PAIRABLE_HOST_BUSY.store(false, Ordering::SeqCst);
            PAIRABLE_LISTEN_PORT.store(0, Ordering::SeqCst);
            pairable_mdns::stop();
            set_last_error("pairable mDNS: not registered");
            return 3;
        }
    }

    PAIRABLE_LISTEN_PORT.store(port, Ordering::SeqCst);
    set_pairable_phase("awaiting_settings_tap");
    let mdns_ip = pairable_mdns::advertised_ipv4();
    set_last_error(format!(
        "Wireless pairing host “Kratius Hidden” on {mdns_ip}:{port} (id {mdns_id}). Tap it in Settings → Pair with host (device passcode first on iOS 27; 6-digit PIN in app if shown)."
    ));
    RP_PAIRABLE_HOST_PENDING
}

fn copy_pairable_mdns_string(slot: &Mutex<String>) -> *const c_char {
    thread_local! {
        static BUF: RefCell<CString> = RefCell::new(CString::new("").unwrap());
    }
    let s = slot.lock().map(|g| g.clone()).unwrap_or_default();
    let c = CString::new(s).unwrap_or_else(|_| CString::new("").unwrap());
    BUF.with(|buf| {
        let mut out = buf.borrow_mut();
        *out = c;
        out.as_ptr()
    })
}

#[no_mangle]
pub extern "C" fn minimuxer_pairable_mdns_identifier() -> *const c_char {
    copy_pairable_mdns_string(&PAIRABLE_MDNS_ID)
}

#[no_mangle]
pub extern "C" fn minimuxer_pairable_mdns_auth_tag() -> *const c_char {
    copy_pairable_mdns_string(&PAIRABLE_MDNS_AUTH)
}

#[no_mangle]
pub extern "C" fn minimuxer_pairable_mdns_wire_ver() -> *const c_char {
    copy_pairable_mdns_string(&PAIRABLE_MDNS_VER)
}

#[no_mangle]
pub extern "C" fn minimuxer_pairable_mdns_ready() -> i32 {
    if pairable_mdns::is_registered() {
        1
    } else {
        0
    }
}

static PAIRABLE_MDNS_IP: Lazy<Mutex<String>> = Lazy::new(|| Mutex::new(String::new()));

#[no_mangle]
pub extern "C" fn minimuxer_pairable_mdns_ipv4() -> *const c_char {
    let s = pairable_mdns::advertised_ipv4();
    if let Ok(mut slot) = PAIRABLE_MDNS_IP.lock() {
        *slot = s;
    }
    copy_pairable_mdns_string(&PAIRABLE_MDNS_IP)
}

#[no_mangle]
pub extern "C" fn minimuxer_rp_set_remotepairing_port(port: u16) {
    rppairing::set_remotepairing_bonjour_port(port);
}

/// Pair-with-host label shown in Settings (must match Swift `BuildInfo.bonjourPairingName` / Bonjour TXT).
#[no_mangle]
pub extern "C" fn minimuxer_set_rp_host_label(label: *const c_char) -> i32 {
    if label.is_null() {
        set_last_error("minimuxer_set_rp_host_label: null label");
        return 1;
    }
    let s = match unsafe { CStr::from_ptr(label) }.to_str() {
        Ok(s) => s,
        Err(e) => {
            set_last_error(format!("minimuxer_set_rp_host_label: invalid utf8: {e}"));
            return 2;
        }
    };
    rppairing::set_rp_host_label(s.to_string());
    0
}

/// LAN scan for `RPPairing` on Wi‑Fi / loopback (same phone cannot self-browse Bonjour). Returns 0 if not found.
#[no_mangle]
pub extern "C" fn minimuxer_discover_remotepairing_port() -> u16 {
    let hosts = rp_rsd_host_candidates();
    let host_list = hosts
        .iter()
        .map(|h| h.to_string())
        .collect::<Vec<_>>()
        .join(", ");
    let found = RUNTIME.block_on(rppairing::discover_rppairing_port_hosts(&hosts));
    match found {
        Ok((host, port)) => {
            rppairing::set_remotepairing_bonjour_port(port);
            set_last_error(format!("RPPairing on {host}:{port} (scan [{host_list}])"));
            port
        }
        Err(e) => {
            set_last_error(format!("RPPairing scan on [{host_list}]: {}", format_idevice_error(&e)));
            0
        }
    }
}

#[no_mangle]
pub extern "C" fn minimuxer_rp_add_peer_host(host: *const c_char) -> i32 {
    if host.is_null() {
        return 1;
    }
    let s = match unsafe { CStr::from_ptr(host) }.to_str() {
        Ok(s) => s.trim(),
        Err(_) => return 2,
    };
    let parsed: Ipv4Addr = match s.parse() {
        Ok(ip) => ip,
        Err(_) => {
            set_last_error(format!("invalid ipv4 for rp peer host: {s}"));
            return 3;
        }
    };
    if let Ok(mut g) = RP_EXTRA_HOSTS.lock() {
        if !g.contains(&parsed) {
            g.push(parsed);
        }
    }
    0
}

#[no_mangle]
pub extern "C" fn minimuxer_rp_clear_peer_hosts() {
    if let Ok(mut g) = RP_EXTRA_HOSTS.lock() {
        g.clear();
    }
}

/// Pair to a known host/port (from Bonjour `_remotepairing._tcp`).
#[no_mangle]
pub extern "C" fn minimuxer_rp_pair_to(
    host: *const c_char,
    port: u16,
    save_path: *const c_char,
) -> i32 {
    if host.is_null() || save_path.is_null() || port == 0 {
        set_last_error("minimuxer_rp_pair_to: invalid argument");
        return 1;
    }
    let host_str = match unsafe { CStr::from_ptr(host) }.to_str() {
        Ok(s) => s,
        Err(e) => {
            set_last_error(format!("host utf8: {e}"));
            return 2;
        }
    };
    let path = match unsafe { CStr::from_ptr(save_path) }.to_str() {
        Ok(s) => s,
        Err(e) => {
            set_last_error(format!("path utf8: {e}"));
            return 3;
        }
    };
    let ip: Ipv4Addr = match host_str.parse() {
        Ok(ip) => ip,
        Err(_) => {
            set_last_error(format!("not an ipv4 address: {host_str}"));
            return 4;
        }
    };
    let save = Path::new(path);
    match RUNTIME.block_on(rppairing::pair_client_to(ip, port, save, true)) {
        Ok(()) => match rppairing::read_rp_pairing_file(save) {
            Ok(rp) => {
                store_rp_pairing(rp);
                set_last_error("");
                0
            }
            Err(e) => {
                set_last_error(format!("pair ok but file unreadable: {e}"));
                5
            }
        },
        Err(e) => {
            set_last_error(format!("RPPairing to {host_str}:{port} failed: {e}"));
            LOCKDOWN_LOOPBACK_BLOCKED
        }
    }
}

#[no_mangle]
pub extern "C" fn minimuxer_submit_rp_pin(pin: *const c_char) -> i32 {
    if pin.is_null() {
        set_last_error("minimuxer_submit_rp_pin: null pin");
        return 1;
    }
    let s = match unsafe { CStr::from_ptr(pin) }.to_str() {
        Ok(s) => s.trim().to_string(),
        Err(e) => {
            set_last_error(format!("invalid pin utf8: {e}"));
            return 2;
        }
    };
    if s.len() != 6 {
        set_last_error("PIN must be 6 digits");
        return 3;
    }
    rppairing::submit_rp_pin(s);
    set_last_error("");
    0
}

#[no_mangle]
pub extern "C" fn minimuxer_rp_awaiting_pin() -> i32 {
    if rppairing::is_awaiting_rp_pin() {
        1
    } else {
        0
    }
}

/// Client RPPairing to 10.7.0.1 (no Settings host list needed).
#[no_mangle]
pub extern "C" fn minimuxer_rp_loopback_pair_start(save_path: *const c_char) -> i32 {
    if save_path.is_null() {
        set_last_error("minimuxer_rp_loopback_pair_start: null save_path");
        return 1;
    }
    let path = match unsafe { CStr::from_ptr(save_path) }.to_str() {
        Ok(s) => s,
        Err(e) => {
            set_last_error(format!("invalid save path utf8: {e}"));
            return 2;
        }
    };
    if RP_LOOPBACK_PAIR_BUSY.swap(true, Ordering::SeqCst) {
        set_last_error("RPPairing over VPN already in progress");
        return RP_PAIRABLE_HOST_PENDING;
    }
    if let Ok(mut res) = RP_LOOPBACK_PAIR_RESULT.lock() {
        *res = None;
    }
    let save = PathBuf::from(path);
    RUNTIME.spawn(async move {
        let outcome = rppairing::pair_client_loopback_interactive(lockdown_addr(), &save)
            .await
            .map_err(|e| format!("{e}"));
        if outcome.is_ok() {
            if let Ok(rp) = rppairing::read_rp_pairing_file(&save) {
                store_rp_pairing(rp);
            }
        }
        RP_LOOPBACK_PAIR_BUSY.store(false, Ordering::SeqCst);
        if let Ok(mut res) = RP_LOOPBACK_PAIR_RESULT.lock() {
            *res = Some(outcome);
        }
    });
    set_last_error(
        "Connecting RPPairing on 10.7.0.1… If iOS shows a 6-digit code, enter it below and tap Submit PIN.",
    );
    RP_PAIRABLE_HOST_PENDING
}

#[no_mangle]
pub extern "C" fn minimuxer_rp_loopback_pair_poll() -> i32 {
    if rppairing::is_awaiting_rp_pin() {
        return RP_PIN_REQUIRED;
    }
    let outcome = match RP_LOOPBACK_PAIR_RESULT.lock() {
        Ok(guard) => guard.clone(),
        Err(_) => {
            set_last_error("rp loopback result lock poisoned");
            return 2;
        }
    };
    match outcome {
        None => {
            if RP_LOOPBACK_PAIR_BUSY.load(Ordering::SeqCst) {
                return RP_PAIRABLE_HOST_PENDING;
            }
            set_last_error("RPPairing over VPN not started");
            4
        }
        Some(Ok(())) => {
            set_last_error("");
            0
        }
        Some(Err(e)) => {
            set_last_error(e);
            3
        }
    }
}

/// Clear stuck pairable-host state so `minimuxer_pairable_host_start` can run again.
#[no_mangle]
pub extern "C" fn minimuxer_pairable_host_reset() {
    pairable_mdns::stop();
    set_pairable_phase("idle");
    PAIRABLE_HOST_BUSY.store(false, Ordering::SeqCst);
    PAIRABLE_LISTEN_PORT.store(0, Ordering::SeqCst);
    if let Ok(mut res) = PAIRABLE_RESULT.lock() {
        *res = None;
    }
    if let Ok(mut pin) = PAIRABLE_PIN.lock() {
        *pin = None;
    }
    if let Ok(mut slot) = PAIRABLE_PIN_SLOT.lock() {
        *slot = None;
    }
    set_last_error("");
}

/// Ensures the async runtime is initialized before pairable-host / MB2 calls.
#[no_mangle]
pub extern "C" fn minimuxer_runtime_warmup() -> i32 {
    let _ = &*RUNTIME;
    0
}

/// After pair-to-host completes, returns 0 on success (pairing file saved).
#[no_mangle]
pub extern "C" fn minimuxer_pairable_host_poll() -> i32 {
    sync_pairable_pin_from_slot();
    let outcome = match PAIRABLE_RESULT.lock() {
        Ok(guard) => guard.clone(),
        Err(_) => {
            set_last_error("pairable result lock poisoned");
            return 2;
        }
    };
    match outcome {
        None => {
            if PAIRABLE_HOST_BUSY.load(Ordering::SeqCst) {
                return RP_PAIRABLE_HOST_PENDING;
            }
            set_last_error("pairable host not started");
            4
        }
        Some(Ok(())) => {
            set_last_error("");
            0
        }
        Some(Err(e)) => {
            set_last_error(e);
            3
        }
    }
}

#[no_mangle]
pub extern "C" fn minimuxer_create_backup(backup_path: *const c_char) -> i32 {
    if backup_path.is_null() {
        set_last_error("minimuxer_create_backup: null path");
        return 1;
    }
    let path_str = match unsafe { CStr::from_ptr(backup_path) }.to_str() {
        Ok(s) => s,
        Err(e) => {
            set_last_error(format!("invalid backup path utf8: {e}"));
            return 2;
        }
    };

    let p = Path::new(path_str);
    if let Err(e) = fs::create_dir_all(p) {
        set_last_error(format!("failed to create backup dir: {e}"));
        return 3;
    }

    MB2_CANCEL.store(false, Ordering::SeqCst);

    let res: Result<(), String> = RUNTIME.block_on(async {
        if active_uses_remote_pairing() {
            let rp = ACTIVE_RP_PAIRING
                .read()
                .map_err(|_| "rp pairing lock poisoned".to_string())?
                .clone()
                .ok_or_else(|| "minimuxer not started: no RPPairing file loaded".to_string())?;
            let hosts = rp_rsd_host_candidates();
            let (_handle, _handshake, mut mb2) = rppairing::open_rsd_mb2_hosts(&hosts, &rp)
                .await
                .map_err(|e| format!("RPPairing / RSD MobileBackup2 connect failed: {e}"))?;
            mb2.backup_from_path(p, None, None, &FsBackupDelegate)
                .await
                .map_err(|e| format!("MobileBackup2 backup failed: {e}"))?;
            let _ = mb2.disconnect().await;
        } else {
            let (provider, _pairing) = make_provider()?;
            let mut mb2 = MobileBackup2Client::connect(&provider)
                .await
                .map_err(|e| format!("MobileBackup2 connect failed: {e}"))?;
            mb2.backup_from_path(p, None, None, &FsBackupDelegate)
                .await
                .map_err(|e| format!("MobileBackup2 backup failed: {e}"))?;
            let _ = mb2.disconnect().await;
        }
        Ok(())
    });

    match res {
        Ok(()) => {
            set_last_error("");
            0
        }
        Err(e) => {
            set_last_error(e);
            3
        }
    }
}
