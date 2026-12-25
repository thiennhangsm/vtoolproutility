import Foundation
import Darwin

enum DeviceUDID {
    private typealias MGCopyAnswerFunc = @convention(c) (CFString) -> Unmanaged<CFString>?

    private static var cachedLockdownUDID: String?

    /// Records UDID from lockdown / minimuxer when gestalt is blocked.
    static func recordLockdown(_ value: String?) {
        guard let value else { return }
        let t = value.trimmingCharacters(in: .whitespacesAndNewlines)
        guard looksLikeProvisioningUdid(t) else { return }
        cachedLockdownUDID = t
    }

    /// Device UDID stored in pairing plists (`UDID` / lockdown `UniqueDeviceID`).
    static var current: String? {
        if let cached = cachedLockdownUDID { return cached }
        for key in ["UniqueDeviceID", "InverseDeviceID"] {
            if let s = mobileGestaltString(key), looksLikeProvisioningUdid(s) {
                return s
            }
        }
        return nil
    }

    static func looksLikeProvisioningUdid(_ s: String) -> Bool {
        let t = s.trimmingCharacters(in: .whitespacesAndNewlines)
        guard t.count >= 20, t.count <= 48 else { return false }
        let allowed = CharacterSet(charactersIn: "0123456789ABCDEFabcdef-")
        return t.unicodeScalars.allSatisfy { allowed.contains($0) }
    }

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