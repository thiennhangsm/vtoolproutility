import CryptoKit
import Foundation
import SQLite3

/// Patch extracted hide backup so local FMI state is **off** before MobileBackup2 restore.
enum HideBackupFMIPrep {
    private static let fmiDomain =
        "SysSharedContainerDomain-systemgroup.com.apple.icloud.findmydevice.managed"
    private static let fmipRel = "Library/Preferences/FMIPStateInfo.plist"
    private static let fmiStatusRel = "Library/Preferences/fmi.status.device.plist"

    @discardableResult
    static func applyBeforeRestore(backupRoot: URL, log: @escaping (String) -> Void) -> Bool {
        let dbURL = backupRoot.appendingPathComponent("Manifest.db")
        guard FileManager.default.fileExists(atPath: dbURL.path) else {
            log("FMI prep: Manifest.db missing — skip.")
            return false
        }
        let result = patchFMIPAndStatus(backupRoot: backupRoot, dbURL: dbURL, log: log)
        if result.fmipReady || result.statusReady {
            log(
                "FMI staged for restore: FMIPStateInfo=\(result.fmipReady ? "yes" : "missing"), "
                    + "fmi.status.device=\(result.statusReady ? "yes" : "missing")."
            )
            log("FMI is not on the phone yet — applies to device only after MobileBackup2 restore succeeds.")
        } else {
            log("FMI prep failed — no Find My plists could be written into the hide backup.")
        }
        return result.fmipReady || result.statusReady
    }

    private struct PrepResult {
        var fmipReady = false
        var statusReady = false
    }

    private static func sha1FileID(domain: String, relativePath: String) -> String {
        let s = "\(domain)-\(relativePath)"
        let digest = Insecure.SHA1.hash(data: Data(s.utf8))
        return digest.map { String(format: "%02x", $0) }.joined()
    }

    private static func blobPath(backupRoot: URL, fileID: String) -> URL {
        let flat = backupRoot.appendingPathComponent(fileID)
        if FileManager.default.fileExists(atPath: flat.path) { return flat }
        let nested = backupRoot.appendingPathComponent(String(fileID.prefix(2))).appendingPathComponent(fileID)
        return nested
    }

    private static func ensureBlobDir(for url: URL) {
        try? FileManager.default.createDirectory(
            at: url.deletingLastPathComponent(),
            withIntermediateDirectories: true
        )
    }

    private static func patchFMIPAndStatus(
        backupRoot: URL,
        dbURL: URL,
        log: @escaping (String) -> Void
    ) -> PrepResult {
        var out = PrepResult()
        var db: OpaquePointer?
        guard sqlite3_open_v2(dbURL.path, &db, SQLITE_OPEN_READWRITE, nil) == SQLITE_OK, let db else {
            return out
        }
        defer { sqlite3_close(db) }

        guard let templateFlags = manifestFlagsForTemplate(db: db) else {
            log("FMI prep: no template row in Manifest.db.")
            return out
        }

        out.fmipReady = writeFMIPState(backupRoot: backupRoot, db: db, flags: templateFlags, log: log)
        out.statusReady = writeFMIStatusDevice(backupRoot: backupRoot, db: db, flags: templateFlags, log: log)
        return out
    }

    private static func manifestFlagsForTemplate(db: OpaquePointer) -> Int32? {
        var stmt: OpaquePointer?
        let sql = """
            SELECT flags, file FROM Files
            WHERE domain = ? AND relativePath = ? LIMIT 1
            """
        guard sqlite3_prepare_v2(db, sql, -1, &stmt, nil) == SQLITE_OK, let stmt else { return nil }
        defer { sqlite3_finalize(stmt) }
        fmiDomain.withCString { sqlite3_bind_text(stmt, 1, $0, -1, nil) }
        fmipRel.withCString { sqlite3_bind_text(stmt, 2, $0, -1, nil) }
        guard sqlite3_step(stmt) == SQLITE_ROW else {
            let fallback = """
                SELECT flags, file FROM Files WHERE relativePath = ? LIMIT 1
                """
            var stmt2: OpaquePointer?
            guard sqlite3_prepare_v2(db, fallback, -1, &stmt2, nil) == SQLITE_OK, let stmt2 else { return nil }
            defer { sqlite3_finalize(stmt2) }
            fmipRel.withCString { sqlite3_bind_text(stmt2, 1, $0, -1, nil) }
            guard sqlite3_step(stmt2) == SQLITE_ROW else { return nil }
            return sqlite3_column_int(stmt2, 0)
        }
        return sqlite3_column_int(stmt, 0)
    }

    private static func templateBlob(db: OpaquePointer) -> Data? {
        var stmt: OpaquePointer?
        let sql = "SELECT file FROM Files WHERE relativePath = ? LIMIT 1"
        guard sqlite3_prepare_v2(db, sql, -1, &stmt, nil) == SQLITE_OK, let stmt else { return nil }
        defer { sqlite3_finalize(stmt) }
        fmipRel.withCString { sqlite3_bind_text(stmt, 1, $0, -1, nil) }
        guard sqlite3_step(stmt) == SQLITE_ROW,
              let blob = sqlite3_column_blob(stmt, 0)
        else { return nil }
        return Data(bytes: blob, count: Int(sqlite3_column_bytes(stmt, 0)))
    }

    private static func writeFMIPState(
        backupRoot: URL,
        db: OpaquePointer,
        flags: Int32,
        log: @escaping (String) -> Void
    ) -> Bool {
        let fmipFID = sha1FileID(domain: fmiDomain, relativePath: fmipRel)
        let fmipURL = blobPath(backupRoot: backupRoot, fileID: fmipFID)
        ensureBlobDir(for: fmipURL)

        var plist: [String: Any] = ["fmipActive": 0, "fmipLostModeType": 0]
        if FileManager.default.fileExists(atPath: fmipURL.path),
           let fmipIn = try? Data(contentsOf: fmipURL),
           let existing = try? PropertyListSerialization.propertyList(from: fmipIn, format: nil) as? [String: Any] {
            plist = existing
            plist["fmipActive"] = 0
            plist["fmipLostModeType"] = 0
        }

        guard let fmipOut = try? PropertyListSerialization.data(fromPropertyList: plist, format: .binary, options: 0),
              (try? fmipOut.write(to: fmipURL, options: .atomic)) != nil
        else {
            log("FMI prep: could not write \(fmipRel) blob.")
            return false
        }

        guard upsertManifest(
            db: db,
            fileID: fmipFID,
            domain: fmiDomain,
            relativePath: fmipRel,
            flags: flags
        ) else { return false }

        log("FMI prep: \(fmipRel) → fmipActive=0 (restore payload).")
        return true
    }

    private static func writeFMIStatusDevice(
        backupRoot: URL,
        db: OpaquePointer,
        flags: Int32,
        log: @escaping (String) -> Void
    ) -> Bool {
        let statusPlist: [String: Any] = [
            "status": "off",
            "fmi.status": "off",
            "deviceFindMyEnabled": false,
            "fmipActive": 0,
        ]
        guard let statusData = try? PropertyListSerialization.data(
            fromPropertyList: statusPlist,
            format: .binary,
            options: 0
        ) else { return false }

        let statusFID = sha1FileID(domain: fmiDomain, relativePath: fmiStatusRel)
        let statusURL = blobPath(backupRoot: backupRoot, fileID: statusFID)
        ensureBlobDir(for: statusURL)
        guard (try? statusData.write(to: statusURL, options: .atomic)) != nil else { return false }

        guard upsertManifest(
            db: db,
            fileID: statusFID,
            domain: fmiDomain,
            relativePath: fmiStatusRel,
            flags: flags
        ) else { return false }

        log("FMI prep: \(fmiStatusRel) written (restore payload).")
        return true
    }

    private static func upsertManifest(
        db: OpaquePointer,
        fileID: String,
        domain: String,
        relativePath: String,
        flags: Int32
    ) -> Bool {
        guard let templateData = templateBlob(db: db) else {
            // Minimal placeholder blob if manifest had no FMIP template file column.
            let empty: [String: Any] = [:]
            guard let blob = try? PropertyListSerialization.data(fromPropertyList: empty, format: .binary, options: 0)
            else { return false }
            return upsertManifest(db: db, fileID: fileID, domain: domain, relativePath: relativePath, flags: flags, template: blob)
        }
        return upsertManifest(db: db, fileID: fileID, domain: domain, relativePath: relativePath, flags: flags, template: templateData)
    }

    private static func upsertManifest(
        db: OpaquePointer,
        fileID: String,
        domain: String,
        relativePath: String,
        flags: Int32,
        template: Data
    ) -> Bool {
        let upsert = """
            INSERT OR REPLACE INTO Files (fileID, domain, relativePath, flags, file)
            VALUES (?, ?, ?, ?, ?)
            """
        var ins: OpaquePointer?
        guard sqlite3_prepare_v2(db, upsert, -1, &ins, nil) == SQLITE_OK, let ins else { return false }
        defer { sqlite3_finalize(ins) }

        sqlite3_bind_text(ins, 1, (fileID as NSString).utf8String, -1, nil)
        sqlite3_bind_text(ins, 2, (domain as NSString).utf8String, -1, nil)
        sqlite3_bind_text(ins, 3, (relativePath as NSString).utf8String, -1, nil)
        sqlite3_bind_int(ins, 4, flags)
        template.withUnsafeBytes { raw in
            sqlite3_bind_blob(ins, 5, raw.baseAddress, Int32(template.count), nil)
        }
        return sqlite3_step(ins) == SQLITE_DONE
    }
}