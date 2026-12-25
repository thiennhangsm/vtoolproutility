import Foundation

/// Resolves the value sent to the registration API (hardware serial and/or UDID).
enum RegistrationIdentity {
    struct Resolved: Equatable {
        let value: String
        /// User-facing log label: `serial` or `UDID`.
        let kind: String
    }

    @MainActor
    static func resolve(
        pairingFileURL: URL?,
        pairingUdid: String?,
        lastUdid: String?,
        manualUdid: String? = nil
    ) async -> Resolved? {
        if BuildInfo.registrationPrefersUDID {
            if let r = udidFallback(
                pairingUdid: pairingUdid,
                lastUdid: lastUdid,
                pairingFileURL: pairingFileURL,
                manualUdid: manualUdid
            ) {
                return r
            }
            if let r = await lockdownUdidWithTimeout(seconds: 4.0) {
                return r
            }
            if VToolServeConfig.registrationAllowHardwareSerialFallback,
               let r = localHardwareSerial(pairingFileURL: pairingFileURL) {
                return r
            }
            return nil
        }
        if VToolServeConfig.registrationUsesHardwareSerial {
            if let injected = VToolServeConfig.injectedSerial {
                return Resolved(value: injected, kind: "serial")
            }
            if let r = localHardwareSerial(pairingFileURL: pairingFileURL) {
                return r
            }
            if let r = await lockdownSerialWithTimeout(seconds: 3.5) {
                return r
            }
            if let m = manualUdid?.trimmingCharacters(in: .whitespacesAndNewlines), m.count >= 6 {
                return Resolved(value: m.uppercased(), kind: "serial")
            }
            if let r = udidFallback(pairingUdid: pairingUdid, lastUdid: lastUdid, pairingFileURL: pairingFileURL, manualUdid: manualUdid) {
                return r
            }
            return nil
        }
        guard let id = udidFallback(pairingUdid: pairingUdid, lastUdid: lastUdid, pairingFileURL: pairingFileURL) else {
            return nil
        }
        return Resolved(value: id.value, kind: "UDID")
    }

    private static func localHardwareSerial(pairingFileURL: URL?) -> Resolved? {
        if let s = DeviceSerial.hardwareSerial(), s.count >= 6 {
            return Resolved(value: s, kind: "serial")
        }
        if let s = DeviceSerial.cachedOrHardwareSerial(), s.count >= 6 {
            return Resolved(value: s, kind: "serial")
        }
        if let url = pairingFileURL {
            let exported = DeviceSerial.displaySerial(pairingFile: url, manualFromAbout: nil)
            if exported.isHardware, exported.value != "—", exported.value.count >= 6 {
                return Resolved(value: exported.value, kind: "serial")
            }
        }
        return nil
    }

    private static func lockdownSerialWithTimeout(seconds: TimeInterval) async -> Resolved? {
        await withTaskGroup(of: Resolved?.self) { group in
            group.addTask {
                let s = await Task.detached(priority: .userInitiated) {
                    MinimuxerBridge.hardwareSerial
                }.value
                guard let s, s.count >= 6 else { return nil }
                DeviceSerial.recordLockdownSerial(s)
                return Resolved(value: s, kind: "serial")
            }
            group.addTask {
                try? await Task.sleep(nanoseconds: UInt64(seconds * 1_000_000_000))
                return nil
            }
            let first = await group.next() ?? nil
            group.cancelAll()
            return first
        }
    }

    private static func lockdownUdidWithTimeout(seconds: TimeInterval) async -> Resolved? {
        await withTaskGroup(of: Resolved?.self) { group in
            group.addTask {
                let udid = await Task.detached(priority: .userInitiated) {
                    _ = MinimuxerBridge.probeLockdownSession()
                    return MinimuxerBridge.deviceUdidFromLockdown
                }.value
                guard let udid, DeviceUDID.looksLikeProvisioningUdid(udid) else { return nil }
                DeviceUDID.recordLockdown(udid)
                return Resolved(value: udid, kind: "UDID")
            }
            group.addTask {
                try? await Task.sleep(nanoseconds: UInt64(seconds * 1_000_000_000))
                return nil
            }
            let first = await group.next() ?? nil
            group.cancelAll()
            return first
        }
    }

    private static func udidFallback(
        pairingUdid: String?,
        lastUdid: String?,
        pairingFileURL: URL?,
        manualUdid: String? = nil
    ) -> Resolved? {
        let candidates: [String?] = [
            manualUdid,
            pairingUdid,
            lastUdid,
            DeviceUDID.current,
            pairingFileURL.flatMap { PairingPlistAudit.analyze(fileURL: $0).udidInFileValue },
        ]
        for raw in candidates {
            let t = raw?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
            guard DeviceUDID.looksLikeProvisioningUdid(t) || t.count >= 8 else { continue }
            if DeviceUDID.looksLikeProvisioningUdid(t) {
                DeviceUDID.recordLockdown(t)
            }
            return Resolved(value: t, kind: "UDID")
        }
        return nil
    }
}