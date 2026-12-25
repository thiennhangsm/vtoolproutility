//! Remote Pairing (RPPairing) + CDTunnel + RSD path for iOS 26.4+ loopback.

use std::future::Future;
use std::net::{IpAddr, Ipv4Addr, SocketAddr};
use std::path::Path;
use std::pin::Pin;
use std::time::{Duration, Instant};

use idevice::mobilebackup2::MobileBackup2Client;
use idevice::pairing_file::PairingFile;
use idevice::provider::{RsdProvider, TcpProvider};
use idevice::remote_pairing::RemotePairingLockdownService;
use base64::Engine as _;
use idevice::remote_pairing::{
    PairableHost, PairableHostInfo, RemotePairingClient, RpPairingFile, RpPairingSocket,
    compute_auth_tag, connect_tls_psk_tunnel_native,
};

const RPPAIRING_MAGIC: &[u8] = b"RPPairing";
use idevice::rsd::RsdHandshake;
use idevice::{IdeviceError, IdeviceService, RsdService};
use tokio::io::AsyncReadExt;
use tokio::net::TcpStream;

const RP_PORT_SCAN_START: u16 = 49152;
const RP_PORT_SCAN_END: u16 = 51024;
const RP_PORT_SCAN_END_WIDE: u16 = 65535;
const RP_CONNECT_MS: u64 = 500;
const RP_SCAN_CONNECT_MS: u64 = 120;

static RP_PIN_INBOX: std::sync::Mutex<Option<String>> = std::sync::Mutex::new(None);
static RP_AWAITING_PIN: std::sync::atomic::AtomicBool = std::sync::atomic::AtomicBool::new(false);

pub(crate) fn clear_rp_pin_wait() {
    RP_AWAITING_PIN.store(false, std::sync::atomic::Ordering::SeqCst);
    if let Ok(mut g) = RP_PIN_INBOX.lock() {
        *g = None;
    }
}

pub(crate) fn submit_rp_pin(pin: String) {
    if let Ok(mut g) = RP_PIN_INBOX.lock() {
        *g = Some(pin);
    }
}

pub(crate) fn is_awaiting_rp_pin() -> bool {
    RP_AWAITING_PIN.load(std::sync::atomic::Ordering::SeqCst)
}

async fn wait_for_rp_pin_submission() -> String {
    RP_AWAITING_PIN.store(true, std::sync::atomic::Ordering::SeqCst);
    for _ in 0..6000 {
        if let Ok(mut g) = RP_PIN_INBOX.lock() {
            if let Some(p) = g.take() {
                RP_AWAITING_PIN.store(false, std::sync::atomic::Ordering::SeqCst);
                return p;
            }
        }
        tokio::time::sleep(Duration::from_millis(100)).await;
    }
    RP_AWAITING_PIN.store(false, std::sync::atomic::Ordering::SeqCst);
    "000000".to_string()
}

/// State created before listening so Bonjour TXT matches the pairing conversation.
pub(crate) struct PairableHostSetup {
    pub pairing_file: RpPairingFile,
    pub host_info: PairableHostInfo,
}

const RP_HOST_LABEL_DEFAULT: &str = "Kratius Hidden";
static RP_HOST_LABEL_OVERRIDE: std::sync::Mutex<Option<String>> = std::sync::Mutex::new(None);

pub(crate) fn set_rp_host_label(label: String) {
    let trimmed = label.trim().to_string();
    if trimmed.is_empty() {
        return;
    }
    if let Ok(mut g) = RP_HOST_LABEL_OVERRIDE.lock() {
        *g = Some(trimmed);
    }
}

fn rp_host_label() -> String {
    if let Ok(g) = RP_HOST_LABEL_OVERRIDE.lock() {
        if let Some(ref s) = *g {
            if !s.is_empty() {
                return s.clone();
            }
        }
    }
    RP_HOST_LABEL_DEFAULT.to_string()
}

pub(crate) fn new_pairable_host_setup() -> PairableHostSetup {
    let label = rp_host_label();
    let pairing_file = RpPairingFile::generate(&label);
    let mut host_info = PairableHostInfo::generate(&label, "Mac15,2");
    host_info.wire_protocol_version = 27;
    // Classic pair-setup PIN: Settings shows “enter code” from this host; PIN appears in the app.
    host_info.allows_pinless_pairing = false;
    PairableHostSetup {
        pairing_file,
        host_info,
    }
}

pub(crate) fn pairable_wire_protocol_version(setup: &PairableHostSetup) -> u8 {
    setup.host_info.wire_protocol_version
}

pub(crate) fn mdns_service_identifier(setup: &PairableHostSetup) -> String {
    setup.pairing_file.identifier().to_string()
}

pub(crate) fn mdns_auth_tag_b64(setup: &PairableHostSetup) -> String {
    let id = setup.pairing_file.identifier();
    let tag = compute_auth_tag(&setup.host_info.alt_irk, id);
    base64::engine::general_purpose::STANDARD.encode(tag)
}

pub(crate) fn read_rp_pairing_file(path: &Path) -> Result<RpPairingFile, IdeviceError> {
    let bytes = std::fs::read(path)?;
    RpPairingFile::from_bytes(&bytes)
}

pub(crate) async fn write_rp_pairing_file(path: &Path, file: &RpPairingFile) -> Result<(), IdeviceError> {
    if let Some(parent) = path.parent() {
        std::fs::create_dir_all(parent)?;
    }
    std::fs::write(path, file.to_bytes())?;
    Ok(())
}

async fn tcp_connect_host_port(host: Ipv4Addr, port: u16) -> Result<TcpStream, IdeviceError> {
    tcp_connect_host_port_ms(host, port, RP_CONNECT_MS).await
}

async fn tcp_connect_host_port_ms(
    host: Ipv4Addr,
    port: u16,
    timeout_ms: u64,
) -> Result<TcpStream, IdeviceError> {
    let addr = SocketAddr::new(IpAddr::V4(host), port);
    let stream = tokio::time::timeout(Duration::from_millis(timeout_ms), TcpStream::connect(addr))
        .await
        .map_err(|_| {
            IdeviceError::Socket(std::io::Error::new(
                std::io::ErrorKind::TimedOut,
                "rppairing port connect timeout",
            ))
        })??;
    Ok(stream)
}

async fn looks_like_rppairing_port_ms(host: Ipv4Addr, port: u16, timeout_ms: u64) -> bool {
    let Ok(stream) = tcp_connect_host_port_ms(host, port, timeout_ms).await else {
        return false;
    };
    let mut stream = stream;
    let mut buf = [0u8; RPPAIRING_MAGIC.len()];
    let peek = tokio::time::timeout(Duration::from_millis(250), stream.read(&mut buf)).await;
    let Ok(Ok(n)) = peek else {
        return false;
    };
    n >= RPPAIRING_MAGIC.len() && &buf[..RPPAIRING_MAGIC.len()] == RPPAIRING_MAGIC
}

async fn looks_like_rppairing_port(host: Ipv4Addr, port: u16) -> bool {
    looks_like_rppairing_port_ms(host, port, RP_CONNECT_MS).await
}

static RP_BONJOUR_PORT: std::sync::atomic::AtomicU16 = std::sync::atomic::AtomicU16::new(0);

pub(crate) fn set_remotepairing_bonjour_port(port: u16) {
    RP_BONJOUR_PORT.store(port, std::sync::atomic::Ordering::SeqCst);
}

pub(crate) async fn resolve_rppairing_port(host: Ipv4Addr) -> Result<u16, IdeviceError> {
    let hint = RP_BONJOUR_PORT.load(std::sync::atomic::Ordering::SeqCst);
    if hint != 0 && looks_like_rppairing_port(host, hint).await {
        return Ok(hint);
    }
    discover_rppairing_port(host).await
}

async fn scan_host_for_rppairing_port(
    host: Ipv4Addr,
    start: u16,
    end: u16,
    deadline: Option<Instant>,
) -> Result<u16, IdeviceError> {
    use futures::future::join_all;
    let ports: Vec<u16> = (start..=end).collect();
    for chunk in ports.chunks(48) {
        if let Some(d) = deadline {
            if Instant::now() >= d {
                return Err(IdeviceError::InternalError(
                    "RPPairing port scan time budget used".into(),
                ));
            }
        }
        let futs = chunk.iter().map(|&port| {
            let host = host;
            async move {
                if looks_like_rppairing_port_ms(host, port, RP_SCAN_CONNECT_MS).await {
                    Some(port)
                } else {
                    None
                }
            }
        });
        let found: Vec<Option<u16>> = join_all(futs).await;
        if let Some(port) = found.into_iter().flatten().next() {
            return Ok(port);
        }
    }
    Err(IdeviceError::DeviceNotFound)
}

pub(crate) async fn discover_rppairing_port(host: Ipv4Addr) -> Result<u16, IdeviceError> {
    discover_rppairing_port_before(host, Instant::now() + Duration::from_secs(40)).await
}

async fn discover_rppairing_port_before(
    host: Ipv4Addr,
    deadline: Instant,
) -> Result<u16, IdeviceError> {
    if let Ok(port) =
        scan_host_for_rppairing_port(host, RP_PORT_SCAN_START, RP_PORT_SCAN_END, Some(deadline)).await
    {
        return Ok(port);
    }
    scan_host_for_rppairing_port(
        host,
        RP_PORT_SCAN_END + 1,
        RP_PORT_SCAN_END_WIDE,
        Some(deadline),
    )
    .await
}

/// Wi‑Fi first — same-iPhone restore cannot rely on Bonjour self-browse.
pub(crate) async fn discover_rppairing_port_hosts(
    hosts: &[Ipv4Addr],
) -> Result<(Ipv4Addr, u16), IdeviceError> {
    let deadline = Instant::now() + Duration::from_secs(45);
    let mut last_err = IdeviceError::DeviceNotFound;
    for host in hosts {
        if Instant::now() >= deadline {
            break;
        }
        match discover_rppairing_port_before(*host, deadline).await {
            Ok(port) => return Ok((*host, port)),
            Err(e) => last_err = e,
        }
    }
    Err(last_err)
}

async fn pair_client_on_port(
    host: Ipv4Addr,
    port: u16,
    save_path: &Path,
    interactive_pin: bool,
) -> Result<(), IdeviceError> {
    let label = rp_host_label();
    let mut pairing_file = RpPairingFile::generate(&label);
    let stream = tcp_connect_host_port(host, port).await?;
    let boxed: Box<dyn idevice::ReadWrite> = Box::new(stream);
    let mut client = RemotePairingClient::new(RpPairingSocket::new(boxed), &label);
    if interactive_pin {
        client
            .connect(&mut pairing_file, || wait_for_rp_pin_submission())
            .await?;
    } else {
        client
            .connect(&mut pairing_file, || async { "000000".to_string() })
            .await?;
    }
    write_rp_pairing_file(save_path, &pairing_file).await?;
    Ok(())
}

pub(crate) async fn pair_client_to(
    host: Ipv4Addr,
    port: u16,
    save_path: &Path,
    interactive_pin: bool,
) -> Result<(), IdeviceError> {
    clear_rp_pin_wait();
    pair_client_on_port(host, port, save_path, interactive_pin).await
}

/// Developer Mode pinless / all-zero setup code attempt.
pub(crate) async fn pair_client_loopback_pinless(
    host: Ipv4Addr,
    save_path: &Path,
) -> Result<(), IdeviceError> {
    let port = resolve_rppairing_port(host).await?;
    pair_client_to(host, port, save_path, false).await
}

pub(crate) async fn pair_client_hosts_pinless(
    hosts: &[Ipv4Addr],
    save_path: &Path,
) -> Result<(), IdeviceError> {
    let mut last_err = IdeviceError::DeviceNotFound;
    for host in hosts {
        match pair_client_loopback_pinless(*host, save_path).await {
            Ok(()) => return Ok(()),
            Err(e) => last_err = e,
        }
    }
    Err(last_err)
}

/// Waits for `submit_rp_pin` if iOS shows a 6-digit code.
pub(crate) async fn pair_client_loopback_interactive(
    host: Ipv4Addr,
    save_path: &Path,
) -> Result<(), IdeviceError> {
    let port = resolve_rppairing_port(host).await?;
    clear_rp_pin_wait();
    pair_client_on_port(host, port, save_path, true).await
}

async fn open_remote_pairing_client(
    host: Ipv4Addr,
    port: u16,
    pairing_file: &mut RpPairingFile,
) -> Result<RemotePairingClient<RpPairingSocket<Box<dyn idevice::ReadWrite>>>, IdeviceError> {
    let stream = tcp_connect_host_port(host, port).await?;
    let boxed: Box<dyn idevice::ReadWrite> = Box::new(stream);
    let label = rp_host_label();
    let mut client = RemotePairingClient::new(RpPairingSocket::new(boxed), &label);
    client
        .connect(pairing_file, || async { String::new() })
        .await?;
    Ok(client)
}

async fn mb2_from_rp_tunnel(
    host: Ipv4Addr,
    encryption_key: &[u8],
    tunnel_port: u16,
) -> Result<
    (
        idevice::tcp::handle::AdapterHandle,
        RsdHandshake,
        MobileBackup2Client,
    ),
    IdeviceError,
> {
    let stream = tcp_connect_host_port(host, tunnel_port).await?;
    let cd = connect_tls_psk_tunnel_native(stream, encryption_key).await?;

    let our_ip: IpAddr = cd
        .info
        .client_address
        .parse()
        .map_err(|e| IdeviceError::InternalError(format!("tunnel client address: {e}")))?;
    let their_ip: IpAddr = cd
        .info
        .server_address
        .parse()
        .map_err(|e| IdeviceError::InternalError(format!("tunnel server address: {e}")))?;
    let rsd_port = cd.info.server_rsd_port;
    let mtu = cd.info.mtu as usize;
    let inner = cd.into_inner();
    let mut adapter = idevice::tcp::adapter::Adapter::new(Box::new(inner), our_ip, their_ip);
    adapter.set_mss(mtu.saturating_sub(60));
    let mut handle = adapter.to_async_handle();

    let rsd_stream = handle.connect_to_service_port(rsd_port).await?;
    let mut handshake = RsdHandshake::new(rsd_stream).await?;
    let mb2 = MobileBackup2Client::connect_rsd(&mut handle, &mut handshake).await?;

    Ok((handle, handshake, mb2))
}

/// USB-style: lockdownd → `remotepairingdeviced` → CDTunnel → RSD → MobileBackup2 (no LAN port scan).
pub(crate) async fn open_rsd_mb2_via_lockdown_control(
    host: Ipv4Addr,
    lockdown_pairing: &PairingFile,
    rp_pairing: &RpPairingFile,
) -> Result<
    (
        idevice::tcp::handle::AdapterHandle,
        RsdHandshake,
        MobileBackup2Client,
    ),
    IdeviceError,
> {
    let provider = TcpProvider {
        addr: IpAddr::V4(host),
        scope_id: None,
        pairing_file: lockdown_pairing.clone(),
        label: "kratius-rp-lockdown".to_string(),
    };
    let svc = RemotePairingLockdownService::connect(&provider).await?;
    let label = rp_host_label();
    let mut client = svc.into_client(label.as_str())?;
    let mut pf = rp_pairing.clone();
    client
        .connect(&mut pf, || async { String::new() })
        .await?;
    let encryption_key = client.encryption_key().to_vec();
    let tunnel_port = client.create_tcp_listener().await?;
    drop(client);
    mb2_from_rp_tunnel(host, &encryption_key, tunnel_port).await
}

pub(crate) async fn open_rsd_mb2_via_lockdown_control_hosts(
    hosts: &[Ipv4Addr],
    lockdown_pairing: &PairingFile,
    rp_pairing: &RpPairingFile,
) -> Result<
    (
        idevice::tcp::handle::AdapterHandle,
        RsdHandshake,
        MobileBackup2Client,
    ),
    IdeviceError,
> {
    let mut last_err = IdeviceError::DeviceNotFound;
    for host in hosts {
        match open_rsd_mb2_via_lockdown_control(*host, lockdown_pairing, rp_pairing).await {
            Ok(v) => return Ok(v),
            Err(e) => last_err = e,
        }
    }
    Err(last_err)
}

/// Establish CDTunnel + jktcp adapter + RSD handshake for MobileBackup2-over-RSD.
pub(crate) async fn open_rsd_mb2(
    host: Ipv4Addr,
    pairing_file: &RpPairingFile,
) -> Result<
    (
        idevice::tcp::handle::AdapterHandle,
        RsdHandshake,
        MobileBackup2Client,
    ),
    IdeviceError,
> {
    let port = resolve_rppairing_port(host).await?;
    let mut pf = pairing_file.clone();
    let mut client = open_remote_pairing_client(host, port, &mut pf).await?;
    let encryption_key = client.encryption_key().to_vec();
    let tunnel_port = client.create_tcp_listener().await?;
    drop(client);
    mb2_from_rp_tunnel(host, &encryption_key, tunnel_port).await
}

/// Same as [`open_rsd_mb2`], trying each host (Wi‑Fi before VPN loopback on restore).
pub(crate) async fn open_rsd_mb2_hosts(
    hosts: &[Ipv4Addr],
    pairing_file: &RpPairingFile,
) -> Result<
    (
        idevice::tcp::handle::AdapterHandle,
        RsdHandshake,
        MobileBackup2Client,
    ),
    IdeviceError,
> {
    let mut last_err = IdeviceError::DeviceNotFound;
    for host in hosts {
        match open_rsd_mb2(*host, pairing_file).await {
            Ok(v) => return Ok(v),
            Err(e) => last_err = e,
        }
    }
    Err(last_err)
}

async fn run_pairable_host_on_tcp(
    tcp: tokio::net::TcpStream,
    save_path: &Path,
    pin_slot: std::sync::Arc<std::sync::Mutex<Option<String>>>,
    setup: &PairableHostSetup,
) -> Result<(), IdeviceError> {
    crate::set_pairable_phase("ios_connected");
    let mut host = PairableHost::new(
        RpPairingSocket::new_device(Box::new(tcp) as Box<dyn idevice::ReadWrite>),
        setup.host_info.clone(),
    );
    let mut pairing_file = setup.pairing_file.clone();
    let pin_cb = {
        let pin_slot = pin_slot.clone();
        move |pin: String| {
            let pin_slot = pin_slot.clone();
            async move {
                if let Ok(mut g) = pin_slot.lock() {
                    *g = Some(pin.clone());
                }
                crate::store_pairable_pin_now(&pin);
                if pin == "000000" {
                    crate::set_pairable_phase("pinless_pairing");
                } else {
                    crate::set_pairable_phase("pin_ready");
                }
            }
        }
    };
    let peer_device = host.accept(&mut pairing_file, pin_cb).await?;
    crate::set_pairable_phase("paired");
    let _ = peer_device;
    write_rp_pairing_file(save_path, &pairing_file).await?;
    Ok(())
}

/// Accept Settings connections until pair-setup succeeds (retries after passcode / dropped TCP).
pub(crate) async fn run_pairable_host_accept(
    listener: tokio::net::TcpListener,
    save_path: &Path,
    pin_slot: std::sync::Arc<std::sync::Mutex<Option<String>>>,
    setup: PairableHostSetup,
) -> Result<(), IdeviceError> {
    let deadline = tokio::time::Instant::now() + Duration::from_secs(600);
    let mut last_err: Option<IdeviceError> = None;
    while tokio::time::Instant::now() < deadline {
        crate::set_pairable_phase("awaiting_settings_tap");
        let accept_fut = listener.accept();
        let remaining = deadline.saturating_duration_since(tokio::time::Instant::now());
        let (tcp, _peer) = match tokio::time::timeout(remaining, accept_fut).await {
            Ok(Ok(v)) => v,
            Ok(Err(e)) => return Err(IdeviceError::Socket(e)),
            Err(_) => {
                return Err(last_err.unwrap_or(IdeviceError::InternalError(
                    "pairable host timed out waiting for Settings (10 min)".into(),
                )));
            }
        };
        match run_pairable_host_on_tcp(tcp, save_path, pin_slot.clone(), &setup).await {
            Ok(()) => return Ok(()),
            Err(e) => {
                last_err = Some(e);
                crate::set_pairable_phase("awaiting_settings_tap");
                tokio::time::sleep(Duration::from_millis(800)).await;
            }
        }
    }
    Err(last_err.unwrap_or(IdeviceError::DeviceNotFound))
}

pub(crate) fn spawn_pairable_listener(
    save_path: std::path::PathBuf,
    bind_port: u16,
    listen_port_out: std::sync::Arc<std::sync::atomic::AtomicU16>,
    pin_slot: std::sync::Arc<std::sync::Mutex<Option<String>>>,
    setup: PairableHostSetup,
) -> Pin<Box<dyn Future<Output = Result<(), String>> + Send>> {
    Box::pin(async move {
        let listener = if bind_port == 0 {
            tokio::net::TcpListener::bind(SocketAddr::from(([0, 0, 0, 0], 0)))
                .await
                .map_err(|e| format!("pairable host bind: {e}"))?
        } else {
            tokio::net::TcpListener::bind(SocketAddr::from(([0, 0, 0, 0], bind_port)))
                .await
                .map_err(|e| format!("pairable host bind port {bind_port}: {e}"))?
        };
        let port = listener
            .local_addr()
            .map_err(|e| format!("pairable host local_addr: {e}"))?
            .port();
        listen_port_out.store(port, std::sync::atomic::Ordering::SeqCst);

        let mdns_ip = crate::rp_host_candidates()
            .into_iter()
            .find(|ip| {
                let o = ip.octets();
                !(o[0] == 10 && o[1] == 7)
            })
            .unwrap_or(Ipv4Addr::LOCALHOST);
        if let Err(e) = crate::pairable_mdns::register(port, &setup, mdns_ip) {
            return Err(format!("pairable mDNS on {mdns_ip}:{port}: {e}"));
        }

        crate::set_pairable_phase("listening");
        run_pairable_host_accept(listener, &save_path, pin_slot, setup)
            .await
            .map_err(|e| {
                crate::set_pairable_phase("failed");
                if format!("{e}").contains("pair-verify") {
                    format!(
                        "pairable host: device wanted pair-verify (old pairing) — tap Hide to restart host: {e}"
                    )
                } else {
                    format!("pairable host accept failed: {e}")
                }
            })?;
        Ok(())
    })
}