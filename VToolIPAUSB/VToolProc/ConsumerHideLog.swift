import Foundation

/// End-user log copy — no internal pipeline / tooling names.
enum ConsumerHideLog {
    static var clipboardHeader: String {
        "\(BuildInfo.displayName) \(BuildInfo.releaseVersion)"
    }

    enum Registration {
        static let verifying = "Verifying device license…"
        static let verified = "License verified."
        static let verifiedCached = "License verified (cached)."
        static let identityMissing = "Could not read device identity — open Settings → About or reinstall from your installer."
        static let notAuthorized = "This device is not licensed. Contact support with your UDID."
        static let networkFailed = "License server unreachable — check Wi‑Fi or cellular and try again."
        static let invalidDevice = "Invalid device identity — contact support."
    }

    enum HideICloud {
        static let starting = "Starting Hide iCloud…"
        static let preparing = "Preparing secure profile…"
        static let prepareFailed = "Secure profile missing — reinstall the app from your provider."
        static let applying = "Applying hide — keep this app open (may take 1–2 minutes)."
        static let stepPrepare = "Connecting to system services…"
        static let stepAccess = "Requesting access…"
        static let stepConfirm = "Confirming access…"
        static let stepFinalize = "Writing changes…"
        static let stepCleanup = "Cleaning up temporary files…"
        static let success = "Hide iCloud completed successfully."
        static let notifyOK = "Support team notified."
        static let notifyFailed = "Hide finished — support notification could not be sent."
        static let rebootHint = "Tap **Reboot now** below. After the iPhone restarts, check Settings → Apple ID."
        static let rebootInProgress = "Rebooting…"
        static let rebootFailed = "Could not reboot automatically — hold the side button and power off, then turn on again."
        static func deployFailed(publicHint: String) -> String {
            "Hide could not finish. \(publicHint)"
        }
    }

    static func maskedDeviceSuffix(_ id: String) -> String {
        "…\(String(id.suffix(min(8, id.count))))"
    }
}