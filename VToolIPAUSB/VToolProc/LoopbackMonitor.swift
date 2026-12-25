import Foundation
import Combine
import Darwin

struct NetworkInterface: Identifiable {
    let id = UUID()
    let name: String
    let address: String
}

final class LoopbackMonitor: ObservableObject {
    @Published private(set) var interfaces: [NetworkInterface] = []
    @Published private(set) var lockdowndReachable = false
    @Published private(set) var lastChecked: Date?
    @Published private(set) var isChecking = false

    /// Matches LocalDevVPN / StosVPN loopback tunnel interfaces (10.7.x.x on utun*).
    var vpnInterface: NetworkInterface? {
        interfaces.first { $0.name.hasPrefix("utun") && $0.address.hasPrefix("10.7.") }
    }

    var isTunnelUp: Bool {
        lockdowndReachable || vpnInterface != nil
    }

    /// Primary Wi‑Fi IPv4 (not VPN 10.7.x) — `remoted` / RPPairing often listens here.
    var wifiIPv4: String? {
        Self.wifiIPv4Address(interfaces: interfaces)
    }

    /// Cellular IPv4 fallback when Wi‑Fi has no address (less reliable for RPPairing).
    var cellularIPv4: String? {
        Self.cellularIPv4Address(interfaces: interfaces)
    }

    /// Best LAN address for RPPairing peer list: Wi‑Fi, then cellular.
    var rpPeerIPv4: String? {
        wifiIPv4 ?? cellularIPv4
    }

    static func wifiIPv4Address(interfaces: [NetworkInterface]) -> String? {
        interfaces.first { iface in
            let n = iface.name
            let a = iface.address
            return (n.hasPrefix("en") || n.hasPrefix("wl"))
                && !a.hasPrefix("127.")
                && !a.hasPrefix("10.7.")
                && !a.hasPrefix("169.254.")
        }?.address
    }

    static func cellularIPv4Address(interfaces: [NetworkInterface]) -> String? {
        interfaces.first { iface in
            let n = iface.name
            let a = iface.address
            return n.hasPrefix("pdp_ip")
                && !a.hasPrefix("127.")
                && !a.hasPrefix("169.254.")
        }?.address
    }

    @MainActor
    func refresh() async {
        isChecking = true
        let (detectedInterfaces, reachable) = await Task.detached(priority: .userInitiated) {
            let ifaces = Self.ipv4Interfaces()
            let ok = LockdownHost.defaultCandidates.contains { host in
                Self.probe(host: host, port: 62078, timeout: 0.45)
            }
            return (ifaces, ok)
        }.value

        interfaces = detectedInterfaces
        lockdowndReachable = reachable
        lastChecked = Date()
        isChecking = false
    }

    static func ipv4Interfaces() -> [NetworkInterface] {
        var result: [NetworkInterface] = []
        var ifaddrPtr: UnsafeMutablePointer<ifaddrs>?
        guard getifaddrs(&ifaddrPtr) == 0, let first = ifaddrPtr else {
            return result
        }
        defer { freeifaddrs(ifaddrPtr) }

        var pointer: UnsafeMutablePointer<ifaddrs>? = first
        while let current = pointer {
            let ifa = current.pointee
            if let addrPtr = ifa.ifa_addr, addrPtr.pointee.sa_family == UInt8(AF_INET) {
                var host = [CChar](repeating: 0, count: Int(NI_MAXHOST))
                let length = socklen_t(addrPtr.pointee.sa_len)
                if getnameinfo(addrPtr, length, &host, socklen_t(host.count), nil, 0, NI_NUMERICHOST) == 0 {
                    result.append(
                        NetworkInterface(
                            name: String(cString: ifa.ifa_name),
                            address: String(cString: host)
                        )
                    )
                }
            }
            pointer = ifa.ifa_next
        }
        return result
    }

    static func probe(host: String, port: UInt16, timeout: Double) -> Bool {
        var address = sockaddr_in()
        address.sin_family = sa_family_t(AF_INET)
        address.sin_port = port.bigEndian
        guard inet_pton(AF_INET, host, &address.sin_addr) == 1 else {
            return false
        }

        let descriptor = socket(AF_INET, SOCK_STREAM, 0)
        if descriptor < 0 { return false }
        defer { close(descriptor) }

        let flags = fcntl(descriptor, F_GETFL, 0)
        _ = fcntl(descriptor, F_SETFL, flags | O_NONBLOCK)

        let connectResult = withUnsafePointer(to: &address) { pointer in
            pointer.withMemoryRebound(to: sockaddr.self, capacity: 1) { socketAddress in
                connect(descriptor, socketAddress, socklen_t(MemoryLayout<sockaddr_in>.size))
            }
        }

        if connectResult == 0 { return true }
        if errno != EINPROGRESS { return false }

        var pollDescriptor = pollfd(fd: descriptor, events: Int16(POLLOUT), revents: 0)
        let ready = poll(&pollDescriptor, 1, Int32(timeout * 1000))
        if ready > 0 {
            var socketError: Int32 = 0
            var length = socklen_t(MemoryLayout<Int32>.size)
            getsockopt(descriptor, SOL_SOCKET, SO_ERROR, &socketError, &length)
            return socketError == 0
        }
        return false
    }
}
