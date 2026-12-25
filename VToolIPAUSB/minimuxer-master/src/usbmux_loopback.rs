//! Minimal localhost usbmux (127.0.0.1:27015) → VPN lockdownd peer.
//! Nexa-style restore uses usbmux + `USBMUXD_SOCKET_ADDRESS`, not only raw TCP.

use std::io::{Read, Write};
use std::net::{Ipv4Addr, SocketAddrV4, TcpListener, TcpStream};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::RwLock;
use std::thread;

use plist::{Dictionary, Value};

const LISTEN_PORT: u16 = 27015;
const DEVICE_ID: u32 = 420;
static LISTENER_STARTED: AtomicBool = AtomicBool::new(false);

static PAIRING_PLIST: RwLock<Option<Dictionary>> = RwLock::new(None);
static LOCKDOWN_PEER: RwLock<Ipv4Addr> = RwLock::new(Ipv4Addr::new(10, 7, 0, 1));

fn normalize_lockdown_peer(peer: Ipv4Addr) -> Ipv4Addr {
    let o = peer.octets();
    if o[0] == 10 && o[1] == 7 && o[2] == 1 {
        return Ipv4Addr::new(10, 7, 0, 1);
    }
    peer
}

fn plist_body(dict: &Dictionary) -> Vec<u8> {
    let mut buf = Vec::new();
    plist::to_writer_xml(&mut buf, dict).unwrap_or_default();
    buf
}

fn write_packet(stream: &mut TcpStream, dict: Dictionary, tag: u32) -> std::io::Result<()> {
    let body = plist_body(&dict);
    let size = (16 + body.len()) as u32;
    stream.write_all(&size.to_le_bytes())?;
    stream.write_all(&1u32.to_le_bytes())?; // version
    stream.write_all(&8u32.to_le_bytes())?; // plist message
    stream.write_all(&tag.to_le_bytes())?;
    stream.write_all(&body)?;
    Ok(())
}

fn read_packet(stream: &mut TcpStream) -> std::io::Result<(Dictionary, u32)> {
    let mut header = [0u8; 16];
    stream.read_exact(&mut header)?;
    let size = u32::from_le_bytes(header[0..4].try_into().unwrap()) as usize;
    let tag = u32::from_le_bytes(header[12..16].try_into().unwrap());
    let body_len = size.saturating_sub(16);
    let mut body = vec![0u8; body_len];
    stream.read_exact(&mut body)?;
    let dict: Dictionary = plist::from_bytes(&body)
        .map_err(|e| std::io::Error::new(std::io::ErrorKind::InvalidData, e))?;
    Ok((dict, tag))
}

fn network_address_blob(peer: Ipv4Addr) -> Vec<u8> {
    let mut data = [0u8; 152];
    data[0] = 10;
    data[1] = 0x02;
    data[4..8].copy_from_slice(&peer.octets());
    data.to_vec()
}

fn list_devices(udid: &str, peer: Ipv4Addr) -> Dictionary {
    let mut properties = Dictionary::new();
    properties.insert("ConnectionType".into(), "Network".into());
    properties.insert("DeviceID".into(), DEVICE_ID.into());
    properties.insert(
        "EscapedFullServiceName".into(),
        "com.apple.mobile.lockdown".into(),
    );
    properties.insert("InterfaceIndex".into(), 69.into());
    properties.insert(
        "NetworkAddress".into(),
        Value::Data(network_address_blob(peer).into()),
    );
    properties.insert("SerialNumber".into(), udid.into());

    let mut device = Dictionary::new();
    device.insert("DeviceID".into(), DEVICE_ID.into());
    device.insert("MessageType".into(), "Attached".into());
    device.insert("Properties".into(), properties.into());

    let mut output = Dictionary::new();
    output.insert("DeviceList".into(), vec![device.into()].into());
    output
}

fn connect_port(dict: &Dictionary) -> Option<u16> {
    let raw = dict.get("PortNumber")?;
    let port_u = match raw {
        Value::Integer(i) => i.as_unsigned()? as u16,
        _ => return None,
    };
    Some(u16::from_be(port_u))
}

fn bridge(mut client: TcpStream, mut device: TcpStream) {
    let mut dev_read = match device.try_clone() {
        Ok(s) => s,
        Err(_) => return,
    };
    let mut cli_write = match client.try_clone() {
        Ok(s) => s,
        Err(_) => return,
    };
    thread::spawn(move || {
        let _ = std::io::copy(&mut dev_read, &mut cli_write);
    });
    let _ = std::io::copy(&mut client, &mut device);
}

pub fn set_lockdown_peer(peer: Ipv4Addr) {
    if let Ok(mut g) = LOCKDOWN_PEER.write() {
        *g = normalize_lockdown_peer(peer);
    }
}

pub fn ensure_started(pairing_bytes: &[u8], peer: Ipv4Addr) -> bool {
    set_lockdown_peer(peer);
    let dict: Dictionary = match plist::from_bytes(pairing_bytes) {
        Ok(d) => d,
        Err(_) => return false,
    };
    let udid = match dict.get("UDID").and_then(|v| v.as_string()) {
        Some(u) if !u.is_empty() => u.to_string(),
        _ => return false,
    };
    if let Ok(mut g) = PAIRING_PLIST.write() {
        *g = Some(dict);
    }
  std::env::set_var(
        "USBMUXD_SOCKET_ADDRESS",
        format!("127.0.0.1:{LISTEN_PORT}"),
    );
    if LISTENER_STARTED.swap(true, Ordering::SeqCst) {
        return true;
    }
    thread::Builder::new()
        .name("usbmux-loopback".into())
        .spawn(|| listen_loop(udid))
        .ok();
    true
}

fn listen_loop(udid: String) {
    let listener = match TcpListener::bind(SocketAddrV4::new(
        Ipv4Addr::new(127, 0, 0, 1),
        LISTEN_PORT,
    )) {
        Ok(l) => l,
        Err(_) => {
            LISTENER_STARTED.store(false, Ordering::SeqCst);
            return;
        }
    };
    for stream in listener.incoming().flatten() {
        let _ = handle_client(stream, udid.clone());
    }
}

fn handle_client(mut client: TcpStream, udid: String) -> std::io::Result<()> {
    let peer = normalize_lockdown_peer(
        LOCKDOWN_PEER
            .read()
            .map(|g| *g)
            .unwrap_or(Ipv4Addr::new(10, 7, 0, 1)),
    );
    let pairing = PAIRING_PLIST.read().ok().and_then(|g| g.clone());

    loop {
        let (dict, tag) = match read_packet(&mut client) {
            Ok(p) => p,
            Err(_) => return Ok(()),
        };
        let msg = dict
            .get("MessageType")
            .and_then(|v| v.as_string())
            .unwrap_or_default();

        match msg {
            "ListDevices" | "Listen" => {
                write_packet(&mut client, list_devices(&udid, peer), tag)?;
            }
            "ReadPairRecord" => {
                let Some(pairing) = pairing.clone() else {
                    continue;
                };
                let body = plist_body(&pairing);
                let mut out = Dictionary::new();
                out.insert("PairRecordData".into(), Value::Data(body));
                write_packet(&mut client, out, tag)?;
            }
            "Connect" => {
                let Some(port) = connect_port(&dict) else {
                    continue;
                };
                let device_addr = SocketAddrV4::new(peer, port);
                let device = match TcpStream::connect_timeout(
                    &device_addr.into(),
                    std::time::Duration::from_secs(15),
                ) {
                    Ok(s) => s,
                    Err(_) => {
                        let mut err = Dictionary::new();
                        err.insert("MessageType".into(), "Result".into());
                        err.insert("Number".into(), plist::Value::Integer(3u64.into()));
                        write_packet(&mut client, err, tag)?;
                        return Ok(());
                    }
                };
                let mut ok = Dictionary::new();
                ok.insert("MessageType".into(), "Result".into());
                ok.insert("Number".into(), plist::Value::Integer(0u64.into()));
                write_packet(&mut client, ok, tag)?;
                bridge(client, device);
                return Ok(());
            }
            "ReadBUID" => {
                let mut out = Dictionary::new();
                out.insert("BUID".into(), "kratiusproc-buid".into());
                write_packet(&mut client, out, tag)?;
            }
            _ => {}
        }
    }
}