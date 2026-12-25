import Foundation
import Darwin

enum DeviceSerial {
    enum Source: String {
        case iokit = "IOKit"
        case mobileGestalt = "MobileGestalt"
        case pairingPlist = "Pairing export"
        case pairingUdid = "Pairing UDID"
        case pasted = "Settings → About"
        case lockdown = "Lockdown"
        case none = "Unavailable"
    }

    /// Hardware / pasted serial only — never substitutes pairing-file UDID (show UDID via `maskedUdidFromPairingFile`).
    static func displaySerial(pairingFile: URL?, manualFromAbout: String? = nil) -> (value: String, isHardware: Bool, source: Source) {
        if let hw = hardwareSerial() {
            return (hw, true, lastResolvedSource)
        }
        if let pasted = normalizedManualSerial(manualFromAbout) {
            return (pasted, true, .pasted)
        }
        if let url = pairingFile, let exported = serialFromPairingPlist(url) {
            return (exported, true, .pairingPlist)
        }
        if let udid = DeviceUDID.current, !udid.isEmpty {
            return (udid, false, .mobileGestalt)
        }
        return ("—", false, .none)
    }

    static func maskedUdidFromPairingFile(_ url: URL?) -> (full: String, masked: String)? {
        guard let url, let full = udidFromPairingPlist(url), !full.isEmpty else { return nil }
        let masked = full.count > 8 ? "…" + String(full.suffix(8)) : "…\(full)"
        return (full, masked)
    }

    private static func normalizedManualSerial(_ raw: String?) -> String? {
        guard let raw else { return nil }
        let t = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        guard looksLikeDeviceSerial(t) else { return nil }
        return t
    }

    static func udidFromPairingPlist(_ url: URL) -> String? {
        guard let data = try? Data(contentsOf: url),
              let plist = try? PropertyListSerialization.propertyList(from: data, format: nil) as? [String: Any],
              let u = (plist["UDID"] as? String)?.trimmingCharacters(in: .whitespacesAndNewlines),
              !u.isEmpty
        else { return nil }
        return u
    }

    private(set) static var lastResolvedSource: Source = .none

    static var isHardwareSerial: Bool {
        hardwareSerial() != nil
    }

    static func serialFromPairingPlist(_ url: URL) -> String? {
        guard let data = try? Data(contentsOf: url),
              let plist = try? PropertyListSerialization.propertyList(from: data, format: nil) as? [String: Any]
        else { return nil }
        for key in ["SerialNumber", "Serial", "serial"] {
            if let s = plist[key] as? String {
                let t = s.trimmingCharacters(in: .whitespacesAndNewlines)
                if !t.isEmpty { return t }
            }
        }
        return nil
    }

    /// Reads the factory serial on-device (IOKit first — works on most sideloads; Gestalt needs entitlements).
    static func hardwareSerial() -> String? {
        if let s = iokitPlatformSerial() {
            lastResolvedSource = .iokit
            return s
        }
        for key in ["SerialNumber", "MLBSerialNumber", "DieId"] {
            if let s = mobileGestaltString(key), looksLikeDeviceSerial(s) {
                lastResolvedSource = .mobileGestalt
                return s
            }
        }
        lastResolvedSource = .none
        return nil
    }

    static func recordLockdownSerial(_ value: String?) {
        guard let value, looksLikeDeviceSerial(value) else { return }
        lastResolvedSource = .lockdown
        cachedLockdownSerial = value
    }

    private static var cachedLockdownSerial: String?

    static func cachedOrHardwareSerial() -> String? {
        if let c = cachedLockdownSerial { return c }
        return hardwareSerial()
    }

    private static func looksLikeDeviceSerial(_ s: String) -> Bool {
        let t = s.trimmingCharacters(in: .whitespacesAndNewlines)
        guard t.count >= 6, t.count <= 32 else { return false }
        let allowed = CharacterSet.alphanumerics.union(CharacterSet(charactersIn: "-"))
        return t.unicodeScalars.allSatisfy { allowed.contains($0) }
    }

    private static func iokitPlatformSerial() -> String? {
        guard let cstr = kratius_platform_serial_cstr(), cstr.pointee != 0 else { return nil }
        let s = String(cString: cstr)
        let t = s.trimmingCharacters(in: CharacterSet.whitespacesAndNewlines)
        guard looksLikeDeviceSerial(t) else { return nil }
        return t
    }

    private typealias MGCopyAnswerFunc = @convention(c) (CFString) -> Unmanaged<CFString>?

    private static func mobileGestaltString(_ key: String) -> String? {
        guard let handle = dlopen("/usr/lib/libMobileGestalt.dylib", RTLD_LAZY) else {
            return nil
        }
        defer { dlclose(handle) }
        guard let symbol = dlsym(handle, "MGCopyAnswer") else { return nil }
        let copyAnswer = unsafeBitCast(symbol, to: MGCopyAnswerFunc.self)
        guard let unmanaged = copyAnswer(key as CFString) else { return nil }
        let value = unmanaged.takeRetainedValue() as String
        let trimmed = value.trimmingCharacters(in: .whitespacesAndNewlines)
        return trimmed.isEmpty ? nil : trimmed
    }
}