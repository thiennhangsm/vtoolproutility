//! mDNS advertisement for `_remotepairing-pairable-host._tcp` (Settings → Pair with host).

use std::collections::HashMap;
use std::net::{IpAddr, Ipv4Addr};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Mutex;

use mdns_sd::{ServiceDaemon, ServiceInfo};
use once_cell::sync::Lazy;

use crate::rppairing::PairableHostSetup;

static DAEMON: Lazy<Mutex<Option<ServiceDaemon>>> = Lazy::new(|| Mutex::new(None));
static REGISTERED: AtomicBool = AtomicBool::new(false);
static ADVERTISED_IP: Lazy<Mutex<String>> = Lazy::new(|| Mutex::new(String::new()));

pub fn stop() {
    REGISTERED.store(false, Ordering::SeqCst);
    if let Ok(mut ip) = ADVERTISED_IP.lock() {
        *ip = String::new();
    }
    if let Ok(mut g) = DAEMON.lock() {
        *g = None;
    }
}

pub fn is_registered() -> bool {
    REGISTERED.load(Ordering::SeqCst)
}

pub fn register(port: u16, setup: &PairableHostSetup, ip: Ipv4Addr) -> Result<(), String> {
    // On iOS, only mDNSResponder (Swift NetService / Network.framework) may publish
    // `_remotepairing-pairable-host._tcp` — raw multicast is blocked without a special
    // entitlement, so Settings → Pair with host never sees Rust mdns-sd advertisements.
    #[cfg(target_os = "ios")]
    {
        let _ = (port, setup);
        if let Ok(mut slot) = ADVERTISED_IP.lock() {
            *slot = ip.to_string();
        }
        return Ok(());
    }

    stop();
    let id = setup.pairing_file.identifier().to_string();
    let mut props = HashMap::new();
    for (k, v) in setup.host_info.mdns_txt_records(&id) {
        props.insert(k, v);
    }
    let daemon = ServiceDaemon::new().map_err(|e| format!("mdns daemon: {e}"))?;
    let service = ServiceInfo::new(
        "_remotepairing-pairable-host._tcp.local.",
        &id,
        "kratius-hidden.local.",
        IpAddr::V4(ip),
        port,
        props,
    )
    .map_err(|e| format!("mdns service info: {e}"))?;
    daemon
        .register(service)
        .map_err(|e| format!("mdns register: {e}"))?;
    if let Ok(mut g) = DAEMON.lock() {
        *g = Some(daemon);
    }
    REGISTERED.store(true, Ordering::SeqCst);
    if let Ok(mut slot) = ADVERTISED_IP.lock() {
        *slot = ip.to_string();
    }
    Ok(())
}

pub fn advertised_ipv4() -> String {
    ADVERTISED_IP.lock().map(|g| g.clone()).unwrap_or_default()
}