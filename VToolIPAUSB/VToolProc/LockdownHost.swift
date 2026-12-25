import Foundation

/// VPN loopback targets for lockdownd / MobileBackup2 (LocalDevVPN assigns 10.7.x.x on utun).
enum LockdownHost {
    static let pipelineTag = BuildInfo.pipelineTag

    /// Where lockdownd listens on LocalDevVPN (tunnel **peer**). Not the utun **local** IP (10.7.1.x).
    static let lockdowndPeerCandidates = ["10.7.0.1", "10.7.1.2", "10.7.1.1"]

    static let defaultCandidates = lockdowndPeerCandidates

    /// First `:62078` peer that accepts TCP; default tunnel peer is `10.7.0.1`.
    static func resolve(preferredVpnAddress: String?, probe: (String) -> Bool) -> String {
        if let utun = preferredVpnAddress, utun.hasPrefix("10.7.1.") {
            // Informational only — do not dial utun local address for lockdownd.
            _ = utun
        }
        for host in lockdowndPeerCandidates {
            if probe(host) {
                return host
            }
        }
        return "10.7.0.1"
    }

    static func probeSummary(probe: (String) -> Bool) -> String {
        lockdowndPeerCandidates
            .map { "\($0):\(probe($0) ? "62078 open" : "closed")" }
            .joined(separator: ", ")
    }
}