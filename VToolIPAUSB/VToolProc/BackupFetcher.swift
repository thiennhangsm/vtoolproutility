import Foundation

/// Nexa-style: fetch hide backup (server URL when set, else bundled zip → Documents).
enum BackupFetcher {
    static let downloadedZipName = "PrebuiltBackup-downloaded.zip"

    static var documentsDirectory: URL {
        FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0]
    }

    static var extractDirectory: URL {
        documentsDirectory.appendingPathComponent("PrebuiltBackup", isDirectory: true)
    }

    static var manifestPath: URL {
        extractDirectory.appendingPathComponent("Manifest.db")
    }

    /// Returns `true` when `Manifest.db` is present and restore can use `extractDirectory.path`.
    @MainActor
    static func prepareHideBackup(log: @escaping (String) -> Void) async -> Bool {
        if !BuildInfo.bundlesPrebuiltHideBackup {
            log("Hide backup bundle disabled for this build (FMI-only).")
            return true
        }
        if FileManager.default.fileExists(atPath: manifestPath.path) {
            log("Hide backup already on device.")
            maybePatchBackupFMIOptional(log: log)
            return true
        }

        let destZip = documentsDirectory.appendingPathComponent(downloadedZipName)

        if let remote = BuildInfo.backupDownloadURL {
            log("Downloading hide backup from server…")
            do {
                let (tmp, _) = try await URLSession.shared.download(from: remote)
                try? FileManager.default.removeItem(at: destZip)
                try FileManager.default.moveItem(at: tmp, to: destZip)
                log("Backup download finished.")
            } catch {
                log("Server download failed (\(error.localizedDescription)) — using bundled backup.")
            }
        } else {
            log("Fetching hide backup…")
        }

        let zipPath: String?
        if FileManager.default.fileExists(atPath: destZip.path) {
            zipPath = destZip.path
        } else if let bundled = Bundle.main.url(forResource: "PrebuiltBackup", withExtension: "zip") {
            zipPath = bundled.path
            if BuildInfo.backupDownloadURL == nil {
                log("Using bundled hide backup (set BuildInfo.backupDownloadURL for server download).")
            }
        } else {
            log("PrebuiltBackup.zip missing from app bundle.")
            return false
        }

        guard let zipPath else { return false }
        guard MinimuxerBridge.hasExtractZip else {
            log("minimuxer_extract_zip not linked.")
            return false
        }

        try? FileManager.default.removeItem(at: extractDirectory)
        log("Preparing hide backup…")
        let dest = extractDirectory.path
        let (code, err) = await Task.detached(priority: .userInitiated) {
            let rc = MinimuxerBridge.extractZip(zipPath: zipPath, destDir: dest)
            return (rc, rc == 0 ? nil : MinimuxerBridge.lastError)
        }.value

        if code != 0 {
            log("Backup preparation failed: \(err ?? "code \(code)")")
            return false
        }
        log("Hide backup ready.")
        guard FileManager.default.fileExists(atPath: manifestPath.path) else { return false }
        maybePatchBackupFMIOptional(log: log)
        return true
    }

    private static func maybePatchBackupFMIOptional(log: @escaping (String) -> Void) {
        guard BuildInfo.patchFMIInHideBackup else { return }
        log("Optional: patching FMI plists inside PrebuiltBackup…")
        _ = HideBackupFMIPrep.applyBeforeRestore(backupRoot: extractDirectory, log: log)
    }
}