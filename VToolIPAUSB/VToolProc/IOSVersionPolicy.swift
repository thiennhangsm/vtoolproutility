import Foundation

/// Product tiers: iOS 27.2+ = supported full Hide; below = legacy best-effort (install / VPN QA).
enum IOSVersionPolicy {
    /// Gate for wireless Pair-with-host + loopback MB2 (production Hide).
    static let fullHideMinimum = OperatingSystemVersion(majorVersion: 27, minorVersion: 2, patchVersion: 0)

    static var current: OperatingSystemVersion {
        ProcessInfo.processInfo.operatingSystemVersion
    }

    static var versionLabel: String {
        let v = current
        return "\(v.majorVersion).\(v.minorVersion).\(v.patchVersion)"
    }

    static func isAtLeast(_ required: OperatingSystemVersion) -> Bool {
        let c = current
        if c.majorVersion != required.majorVersion {
            return c.majorVersion > required.majorVersion
        }
        if c.minorVersion != required.minorVersion {
            return c.minorVersion > required.minorVersion
        }
        return c.patchVersion >= required.patchVersion
    }

    /// Supported Hide restore path (tested on 27.2 / 27.2.1 / 27.3+).
    static var supportsFullHide: Bool {
        isAtLeast(fullHideMinimum)
    }

    /// Spec alias (`MAC-FIX-27.2-HIDE-FLOW.md`).
    static var isFullRestoreSupported: Bool { supportsFullHide }

    /// Wireless **Settings → Pair with host** (same tier as full Hide).
    static var pairWithHostAvailable: Bool { supportsFullHide }

    /// Shown on legacy iOS — do not instruct Pair with host.
    static var pairWithHostUnavailableMessage: String {
        "Hide restore on this iOS version is install and VPN QA only. Production Hide requires iOS 27.2 or later. Use \(BuildInfo.windowsDesktopTool) on Windows to re-push USB pairing if needed — loopback may still fail on this OS."
    }

    /// iOS 26.x–27.1.x: USB re-push may load plist but loopback StartSession often fails.
    static var isLegacyBestEffortHide: Bool {
        current.majorVersion >= BuildInfo.minimumMajorOS && !supportsFullHide
    }

    static var legacyBannerTitle: String {
        "Best-effort Hide on iOS \(versionLabel)"
    }

    static var legacyBannerBody: String {
        "VPN and pairing push work; loopback may reject PC certs (broken pipe). Production Hide: **iOS 27.2+**. Use this device for install and VPN QA."
    }

    /// Settings → Developer Mode → Wireless Debugging (not present on all builds; never on legacy tier).
    static var wirelessDebuggingHint: String {
        if supportsFullHide {
            return "Wireless Debugging is optional on iOS 27.2+ when VPN is on — use **Pair with host** if the toggle is missing."
        }
        return "Wireless Debugging usually does not appear below iOS 27.2 — use VPN + Windows USB pairing instead."
    }
}