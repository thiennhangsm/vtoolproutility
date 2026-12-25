import Foundation
import Combine

struct PairingError: Error, LocalizedError {
    let message: String
    var errorDescription: String? { message }
}

final class PairingStore: ObservableObject {
    @Published private(set) var hasPairingFile = false
    @Published private(set) var fileSize = 0

    let pairingURL: URL = FileManager.default
        .urls(for: .documentDirectory, in: .userDomainMask)[0]
        .appendingPathComponent("pairingfile.mobiledevicepairing")

  var lockdownSidecarURL: URL {
        pairingURL.deletingLastPathComponent()
            .appendingPathComponent("pairingfile.lockdown.mobiledevicepairing")
    }

    var hasLockdownSidecar: Bool {
        FileManager.default.fileExists(atPath: lockdownSidecarURL.path)
    }

    init() {
        refresh()
    }

    func refresh() {
        let exists = FileManager.default.fileExists(atPath: pairingURL.path)
        hasPairingFile = exists

        if exists,
           let attributes = try? FileManager.default.attributesOfItem(atPath: pairingURL.path),
           let size = attributes[.size] as? NSNumber {
            fileSize = size.intValue
        } else {
            fileSize = 0
        }
    }

    func removePairing() {
        try? FileManager.default.removeItem(at: pairingURL)
        try? FileManager.default.removeItem(at: lockdownSidecarURL)
        refresh()
    }

    /// Wireless Pair-with-host replaces the main RP plist; drop PC lockdown sidecar so loopback can re-pair on-device.
    func removeMainPairingOnly() {
        try? FileManager.default.removeItem(at: pairingURL)
        refresh()
    }

    /// Sidecar overwrites merged lockdown keys in core — remove if main plist is complete.
    func removeLockdownSidecarIfPresent() {
        guard hasLockdownSidecar else { return }
        try? FileManager.default.removeItem(at: lockdownSidecarURL)
    }

    /// Drops a stale on-disk record (wrong format / old import) so self-pair can run again.
    func discardStalePairingFile() {
        guard hasPairingFile else { return }
        removePairing()
    }

    /// On-device lockdownd self-pair over LocalDevVPN loopback (no file import).
    func autoPairIfNeeded() async -> Result<Void, PairingError> {
        refresh()
        if hasPairingFile {
            return .success(())
        }

        let path = pairingURL.path
        let deadline = Date().addingTimeInterval(180)
        while Date() < deadline {
            let code = await Task.detached(priority: .userInitiated) {
                MinimuxerBridge.autoPair(savePath: path)
            }.value

            await MainActor.run { refresh() }

            switch code {
            case 0:
                refresh()
                return .success(())
            case MinimuxerBridge.autoPairPending:
                try? await Task.sleep(nanoseconds: 2_000_000_000)
                continue
            default:
                let detail = MinimuxerBridge.lastError ?? "code \(code)"
                return .failure(PairingError(message: detail))
            }
        }

        return .failure(PairingError(message: "Timed out waiting for pairing approval (Settings → Developer Mode → Other Devices)."))
    }
}
