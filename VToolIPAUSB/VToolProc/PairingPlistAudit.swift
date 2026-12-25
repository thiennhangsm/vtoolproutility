import Foundation

/// On-device checks for `pairingfile.mobiledevicepairing` before loopback restore.
struct PairingPlistAudit {
    let hasLockdown: Bool
    let hasRemotePairing: Bool
    let udidInFile: Bool
    let udidInFileValue: String?
    let deviceUdid: String?
    let udidMatch: Bool?

    /// Masked tail for logs (last 8 chars), e.g. `…A1B2C3D4`.
    var maskedFileUdid: String {
        guard let u = udidInFileValue, !u.isEmpty else { return "—" }
        if u.count <= 8 { return "…\(u)" }
        return "…" + String(u.suffix(8))
    }

    /// Merged USB export with lockdown + RP + UDID (PC export health); not proof loopback accepts on legacy iOS.
    var appearsCompleteMergedExport: Bool {
        hasLockdown && hasRemotePairing && udidInFile && udidMatch != false
    }

    /// iOS 27 wireless **Pair with host** — RP keys in main plist; lockdown lives in sidecar after autopair.
    var isWirelessRemotePairingOnly: Bool {
        hasRemotePairing && !hasLockdown
    }

    var logLine: String {
        var parts = [
            "lockdown=\(hasLockdown)",
            "rp=\(hasRemotePairing)",
            "udid_in_file=\(udidInFile)",
            "udid=\(maskedFileUdid)",
        ]
        if let match = udidMatch {
            parts.append("udid_match=\(match)")
            if match == false, let dev = deviceUdid, !dev.isEmpty {
                let tail = dev.count > 8 ? String(dev.suffix(8)) : dev
                parts.append("device=…\(tail)")
            }
        }
        return parts.joined(separator: " ")
    }

    static func analyze(fileURL: URL, deviceUdid: String? = DeviceUDID.current) -> PairingPlistAudit {
        guard FileManager.default.fileExists(atPath: fileURL.path),
              let data = try? Data(contentsOf: fileURL) else {
            return PairingPlistAudit(
                hasLockdown: false,
                hasRemotePairing: false,
                udidInFile: false,
                udidInFileValue: nil,
                deviceUdid: deviceUdid,
                udidMatch: nil
            )
        }

        let xml = String(data: data, encoding: .utf8) ?? ""
        let plist = (try? PropertyListSerialization.propertyList(from: data, format: nil)) as? [String: Any]

        let hasLockdown = plist?["HostCertificate"] != nil
            && plist?["HostID"] != nil
            && plist?["RootCertificate"] != nil
        let hasRP = plist?["public_key"] != nil
            && plist?["private_key"] != nil
            && plist?["identifier"] != nil
            || xml.contains("public_key") && xml.contains("private_key")

        let udidRaw = (plist?["UDID"] as? String)?.trimmingCharacters(in: .whitespacesAndNewlines)
        let udidInFile = !(udidRaw ?? "").isEmpty

        var match: Bool?
        if udidInFile, let fileUdid = udidRaw, let dev = deviceUdid, !dev.isEmpty {
            match = fileUdid.compare(dev, options: .caseInsensitive) == .orderedSame
        }

        return PairingPlistAudit(
            hasLockdown: hasLockdown,
            hasRemotePairing: hasRP,
            udidInFile: udidInFile,
            udidInFileValue: udidRaw,
            deviceUdid: deviceUdid,
            udidMatch: match
        )
    }
}