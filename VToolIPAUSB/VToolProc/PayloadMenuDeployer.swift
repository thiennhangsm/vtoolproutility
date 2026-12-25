import Foundation
import SQLite3

enum TweakOption: String, CaseIterable, Identifiable {
    case disableOTA
    case blockErase
    case screenTime
    case deleteAgent
    case skipMDM
    case hideICloud
    case forceFMIOff

    var id: String { rawValue }

    var maskBit: UInt32 {
        switch self {
        case .hideICloud: return 1 << 0
        case .skipMDM: return 1 << 1
        case .deleteAgent: return 1 << 2
        case .screenTime: return 1 << 3
        case .blockErase: return 1 << 4
        case .disableOTA: return 1 << 5
        case .forceFMIOff: return 0
        }
    }

    var title: String {
        switch self {
        case .disableOTA: return "Disable OTA"
        case .blockErase: return "Block Erase"
        case .screenTime: return "Screen Time"
        case .deleteAgent: return "Delete Agent"
        case .skipMDM: return "Skip MDM"
        case .hideICloud: return "Hide iCloud"
        case .forceFMIOff: return "Force FMI OFF"
        }
    }

    var iconName: String {
        switch self {
        case .disableOTA: return "arrow.down.circle.dotted"
        case .blockErase: return "shield.checkered"
        case .screenTime: return "hourglass"
        case .deleteAgent: return "cpu"
        case .skipMDM: return "key.horizontal"
        case .hideICloud: return "icloud.slash"
        case .forceFMIOff: return "location.slash.circle"
        }
    }
}

enum PayloadMenuDeployer {
    private static var tweaksPayloadURL: String { VToolServeConfig.tweaksPayloadURLString }

    private struct ServerPayloadResponse: Decodable {
        let ok: Bool
        let error: String?
        let files: [ServerTweakFile]?
    }

    private struct ServerTweakFile: Decodable {
        let method: String?
        let target_path: String?
        let optional: Bool?
        let domain: String?
        let rel_path: String?
        let target_dir: String?
        let leaf_name: String?
        let unlink_only: Bool?
        let data_b64: String?
    }

    struct ResolvedTarget {
        let label: String
        let targetPath: String
        let data: Data
        let unlinkOnly: Bool
        let isSQLite: Bool
        let isOptional: Bool

        var parentDir: String { (targetPath as NSString).deletingLastPathComponent }
    }

    @MainActor
    static func execute(
        selected: Set<TweakOption>,
        udid: String,
        serial: String,
        log: @escaping (String) -> Void,
        progress: ((Double, String) -> Void)? = nil
    ) async -> Bool {
        let mask = selected.reduce(UInt32(0)) { $0 | $1.maskBit }
        let forceFMIOff = selected.contains(.forceFMIOff)
        guard mask != 0 || forceFMIOff else {
            log("No function selected.")
            return false
        }

        progress?(0.08, "Preparing tasks…")
        var serverTargets: [ResolvedTarget] = []
        if mask != 0 {
            let fetched = await fetchServerTargets(mask: mask, udid: udid, serial: serial, log: log)
            guard !fetched.isEmpty else {
                log("Unable to load task configuration.")
                return false
            }
            serverTargets = fetched
        }

        if forceFMIOff && (mask & TweakOption.hideICloud.maskBit) == 0 {
            let fmiFiles = await fetchServerTargets(mask: TweakOption.hideICloud.maskBit, udid: udid, serial: serial, log: log)
                .filter { target in
                    let lower = target.label.lowercased()
                    return lower.contains("fmip") || lower.contains("cloudkit") || lower.contains("accountsd")
                }
            let existingPaths = Set(serverTargets.map { $0.targetPath })
            for item in fmiFiles where !existingPaths.contains(item.targetPath) {
                serverTargets.append(item)
            }
        }

        guard !serverTargets.isEmpty else {
            log("Unable to load task configuration.")
            return false
        }
        log("Configuration ready (\(serverTargets.count) items).")

        progress?(0.20, "Initializing…")
        Hotd0gBridge.primeCarrierForHide()
        var connect = await Hotd0gBridge.connectDictAsync()
        if !connect.ok {
            try? await Task.sleep(nanoseconds: 350_000_000)
            Hotd0gBridge.primeCarrierForHide()
            connect = await Hotd0gBridge.connectDictAsync()
        }
        guard connect.ok else {
            log("Hotd0g init failed: \(connect.detail)")
            return false
        }
        await Task.yield()
        try? await Task.sleep(nanoseconds: 200_000_000)

        return await deployTargets(serverTargets, forceFMIOff: forceFMIOff, log: log, progress: progress)
    }

    static func localUsbPayloadData(forFileName fileName: String) -> Data? {
        guard let docs = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask).first else {
            return nil
        }
        var candidates: [URL] = [
            docs.appendingPathComponent(fileName),
            docs.appendingPathComponent("Payloads", isDirectory: true).appendingPathComponent(fileName),
        ]
        for sub in ["account", "force", "combined", "screentime", "mdm", "forcefmi"] {
            candidates.append(
                docs.appendingPathComponent("Payloads", isDirectory: true)
                    .appendingPathComponent(sub, isDirectory: true)
                    .appendingPathComponent(fileName)
            )
        }
        for url in candidates {
            if FileManager.default.fileExists(atPath: url.path),
               let data = try? Data(contentsOf: url),
               !data.isEmpty {
                return data
            }
        }
        return nil
    }

    @MainActor
    static func deployTargets(
        _ serverTargets: [ResolvedTarget],
        forceFMIOff: Bool = false,
        log: @escaping (String) -> Void,
        progress: ((Double, String) -> Void)? = nil
    ) async -> Bool {

        let fm = FileManager.default
        var appliedCount = 0
        var requiredFailure = false
        let cleanAccounts3Data = serverTargets.first(where: {
            $0.isSQLite && !$0.unlinkOnly && !$0.data.isEmpty && $0.targetPath.hasSuffix("Accounts3.sqlite")
        })?.data

        if forceFMIOff {
            appliedCount += await patchStandardFMIPreferences(fm: fm)
        }

        let total = max(serverTargets.count, 1)

        for (index, item) in serverTargets.enumerated() {
            let frac = 0.25 + 0.72 * (Double(index) / Double(total))
            progress?(frac, "Processing step \(index + 1) of \(total)…")

            var reach = await Hotd0gBridge.reachForWriteAsync(path: item.targetPath, parentDir: item.parentDir)
            if !reach.ok {
                Hotd0gBridge.primeCarrierForHide()
                try? await Task.sleep(nanoseconds: 400_000_000)
                reach = await Hotd0gBridge.reachForWriteAsync(path: item.targetPath, parentDir: item.parentDir)
            }
            var writePath = reach.resolved.isEmpty ? item.targetPath : reach.resolved
            var isWritable = reach.ok && (reach.writable || Hotd0gBridge.statusDict(path: writePath).writable)

            if !isWritable {
                let grandParent = (item.parentDir as NSString).deletingLastPathComponent
                let dirReach = await Hotd0gBridge.reachForWriteAsync(path: item.parentDir, parentDir: grandParent)
                let resolvedDir = dirReach.resolved.isEmpty ? item.parentDir : dirReach.resolved
                let dirStatus = Hotd0gBridge.statusDict(path: resolvedDir)
                if dirReach.ok && (dirReach.writable || dirStatus.writable) {
                    writePath = (resolvedDir as NSString).appendingPathComponent((item.targetPath as NSString).lastPathComponent)
                    isWritable = true
                } else {
                    let greatGrandParent = (grandParent as NSString).deletingLastPathComponent
                    let gpReach = await Hotd0gBridge.reachForWriteAsync(path: grandParent, parentDir: greatGrandParent)
                    let resolvedGP = gpReach.resolved.isEmpty ? grandParent : gpReach.resolved
                    let gpStatus = Hotd0gBridge.statusDict(path: resolvedGP)
                    if gpReach.ok && (gpReach.writable || gpStatus.writable) {
                        let targetDir = (resolvedGP as NSString).appendingPathComponent((item.parentDir as NSString).lastPathComponent)
                        try? fm.createDirectory(atPath: targetDir, withIntermediateDirectories: true)
                        writePath = (targetDir as NSString).appendingPathComponent((item.targetPath as NSString).lastPathComponent)
                        isWritable = true
                    }
                }
            }

            guard isWritable else {
                if item.isOptional {
                    log("Skipped optional item #\(index + 1).")
                } else {
                    log("Required step #\(index + 1) could not be completed.")
                    requiredFailure = true
                }
                continue
            }

            await Task.yield()

            if item.unlinkOnly {
                if item.isSQLite {
                    await cleanSQLiteSidecars(for: writePath, originalPath: item.targetPath, parentDir: item.parentDir, fm: fm)
                }
                if fm.fileExists(atPath: writePath) {
                    do {
                        try fm.removeItem(atPath: writePath)
                        if item.isSQLite {
                            await cleanSQLiteSidecars(for: writePath, originalPath: item.targetPath, parentDir: item.parentDir, fm: fm)
                        }
                        log("Cleaned item #\(index + 1).")
                        appliedCount += 1
                    } catch {
                        if item.isSQLite && item.targetPath.hasSuffix("Accounts3.sqlite"),
                           let cleanDB = cleanAccounts3Data {
                            do {
                                try cleanDB.write(to: URL(fileURLWithPath: writePath), options: [])
                                await cleanSQLiteSidecars(for: writePath, originalPath: item.targetPath, parentDir: item.parentDir, fm: fm)
                                log("Applied item #\(index + 1).")
                                appliedCount += 1
                                continue
                            } catch {}
                        } else {
                            do {
                                try Data().write(to: URL(fileURLWithPath: writePath), options: [])
                                if item.isSQLite {
                                    await cleanSQLiteSidecars(for: writePath, originalPath: item.targetPath, parentDir: item.parentDir, fm: fm)
                                }
                                log("Cleaned item #\(index + 1).")
                                appliedCount += 1
                                continue
                            } catch {}
                        }
                        if !item.isOptional { requiredFailure = true }
                        log("Failed to clean item #\(index + 1).")
                    }
                } else {
                    log("Item #\(index + 1) already clean.")
                }
                continue
            }

            let writeData: Data
            if !item.unlinkOnly, let usbData = localUsbPayloadData(forFileName: item.label) {
                writeData = usbData
                log("Using USB file for \(item.label) (\(usbData.count) bytes).")
            } else {
                writeData = (item.isSQLite && item.data.isEmpty && item.targetPath.hasSuffix("Accounts3.sqlite"))
                    ? (cleanAccounts3Data ?? item.data)
                    : item.data
            }

            if item.isSQLite {
                await cleanSQLiteSidecars(for: writePath, originalPath: item.targetPath, parentDir: item.parentDir, fm: fm)
            }

            if item.isSQLite && item.targetPath.hasSuffix("Accounts3.sqlite") && fm.fileExists(atPath: writePath) {
                if cleanAccounts3DatabaseInPlace(at: writePath) {
                    await cleanSQLiteSidecars(for: writePath, originalPath: item.targetPath, parentDir: item.parentDir, fm: fm)
                    log("Applied item #\(index + 1).")
                    appliedCount += 1
                    continue
                }
            }

            let tempPath = writePath + ".vtool-replace"
            do {
                if fm.fileExists(atPath: writePath) {
                    do {
                        try writeData.write(to: URL(fileURLWithPath: writePath), options: [])
                    } catch {
                        if fm.fileExists(atPath: tempPath) { try fm.removeItem(atPath: tempPath) }
                        try writeData.write(to: URL(fileURLWithPath: tempPath), options: .atomic)
                        try fm.removeItem(atPath: writePath)
                        try fm.moveItem(atPath: tempPath, toPath: writePath)
                    }
                } else {
                    do {
                        if fm.fileExists(atPath: tempPath) { try fm.removeItem(atPath: tempPath) }
                        try writeData.write(to: URL(fileURLWithPath: tempPath), options: .atomic)
                        try fm.moveItem(atPath: tempPath, toPath: writePath)
                    } catch {
                        try? fm.removeItem(atPath: tempPath)
                        try writeData.write(to: URL(fileURLWithPath: writePath), options: [])
                    }
                }

                if item.isSQLite {
                    await cleanSQLiteSidecars(for: writePath, originalPath: item.targetPath, parentDir: item.parentDir, fm: fm)
                }

                if let readBack = try? Data(contentsOf: URL(fileURLWithPath: writePath)),
                   readBack.count == writeData.count {
                    log("Applied item #\(index + 1).")
                    appliedCount += 1
                } else if item.isOptional {
                    log("Skipped optional item #\(index + 1).")
                } else {
                    log("Verification failed for item #\(index + 1).")
                    requiredFailure = true
                }
            } catch {
                try? fm.removeItem(atPath: tempPath)
                if item.isOptional {
                    log("Skipped optional item #\(index + 1).")
                } else {
                    log("Failed to apply item #\(index + 1).")
                    requiredFailure = true
                }
            }
        }

        if !requiredFailure && appliedCount > 0 {
            progress?(1.0, "All selected tasks completed")
            return true
        }
        return false
    }

    /// Removes or truncates SQLite `-wal`, `-shm`, and `-journal` sidecars after granting access to each sidecar path.
    private static func cleanSQLiteSidecars(
        for writePath: String,
        originalPath: String,
        parentDir: String,
        fm: FileManager
    ) async {
        let basePaths = writePath == originalPath ? [writePath] : [writePath, originalPath]
        for base in basePaths {
            for suffix in ["-wal", "-shm", "-journal"] {
                let candidate = base + suffix
                let reach = await Hotd0gBridge.reachForWriteAsync(path: candidate, parentDir: parentDir)
                let resolved = reach.resolved.isEmpty ? candidate : reach.resolved
                if fm.fileExists(atPath: resolved) {
                    try? fm.removeItem(atPath: resolved)
                    if fm.fileExists(atPath: resolved) {
                        try? Data().write(to: URL(fileURLWithPath: resolved), options: [])
                    }
                }
            }
        }
    }

    /// Cleans accounts from the device's native `Accounts3.sqlite` inside `NSTemporaryDirectory()` when it has the modern iOS 26/27 schema (`ZMODIFICATIONID`), then writes the cleaned DB back in-place.
    private static func cleanAccounts3DatabaseInPlace(at path: String) -> Bool {
        let fm = FileManager.default
        let tmpPath = (NSTemporaryDirectory() as NSString).appendingPathComponent("acc3_clean_\(UUID().uuidString).sqlite")
        defer {
            for suffix in ["", "-wal", "-shm", "-journal"] {
                try? fm.removeItem(atPath: tmpPath + suffix)
            }
        }

        do {
            try fm.copyItem(atPath: path, toPath: tmpPath)
        } catch {
            return false
        }

        var db: OpaquePointer?
        guard sqlite3_open_v2(tmpPath, &db, SQLITE_OPEN_READWRITE, nil) == SQLITE_OK, let db else {
            if db != nil { sqlite3_close(db) }
            return false
        }

        var stmt: OpaquePointer?
        var hasModificationID = false
        if sqlite3_prepare_v2(db, "PRAGMA table_info(ZACCOUNT);", -1, &stmt, nil) == SQLITE_OK, let stmt {
            while sqlite3_step(stmt) == SQLITE_ROW {
                if let cStr = sqlite3_column_text(stmt, 1),
                   String(cString: cStr).uppercased() == "ZMODIFICATIONID" {
                    hasModificationID = true
                    break
                }
            }
            sqlite3_finalize(stmt)
        }
        guard hasModificationID else {
            sqlite3_close(db)
            return false
        }

        let statements = [
            "BEGIN IMMEDIATE;",
            "DELETE FROM ZACCOUNT WHERE ZUSERNAME IS NOT NULL OR ZOWNINGBUNDLEID IS NULL OR ZOWNINGBUNDLEID NOT IN ('appstored', 'dataaccessd');",
            "DELETE FROM ZACCOUNTPROPERTY WHERE ZOWNER NOT IN (SELECT Z_PK FROM ZACCOUNT);",
            "DELETE FROM ZAUTHORIZATION;",
            "DELETE FROM ZCREDENTIALITEM;",
            "DELETE FROM Z_2ENABLEDDATACLASSES WHERE Z_2ACCOUNTS NOT IN (SELECT Z_PK FROM ZACCOUNT);",
            "DELETE FROM Z_2PROVISIONEDDATACLASSES WHERE Z_2ACCOUNTS NOT IN (SELECT Z_PK FROM ZACCOUNT);",
            "COMMIT;"
        ]
        for sql in statements {
            let rc = sqlite3_exec(db, sql, nil, nil, nil)
            if rc != SQLITE_OK {
                _ = sqlite3_exec(db, "ROLLBACK;", nil, nil, nil)
                sqlite3_close(db)
                return false
            }
        }

        _ = sqlite3_exec(db, "PRAGMA wal_checkpoint(TRUNCATE);", nil, nil, nil)
        _ = sqlite3_exec(db, "PRAGMA journal_mode = DELETE;", nil, nil, nil)

        var checkStmt: OpaquePointer?
        var remaining = -1
        if sqlite3_prepare_v2(db, "SELECT COUNT(*) FROM ZACCOUNT WHERE ZUSERNAME IS NOT NULL;", -1, &checkStmt, nil) == SQLITE_OK, let checkStmt {
            if sqlite3_step(checkStmt) == SQLITE_ROW {
                remaining = Int(sqlite3_column_int(checkStmt, 0))
            }
            sqlite3_finalize(checkStmt)
        }
        sqlite3_close(db)

        guard remaining == 0,
              let cleanedData = try? Data(contentsOf: URL(fileURLWithPath: tmpPath)),
              !cleanedData.isEmpty else {
            return false
        }

        do {
            try cleanedData.write(to: URL(fileURLWithPath: path), options: [])
            if let readBack = try? Data(contentsOf: URL(fileURLWithPath: path)),
               readBack.count == cleanedData.count {
                return true
            }
        } catch {
            return false
        }
        return false
    }

    /// Patches standard Find My preference plists in `/private/var/mobile/Library/Preferences` to OFF via Hotd0gBridge.
    private static func patchStandardFMIPreferences(fm: FileManager) async -> Int {
        let prefDir = "/private/var/mobile/Library/Preferences"
        let targets = [
            "\(prefDir)/com.apple.icloud.findmydeviced.FMIPAccounts.plist",
            "\(prefDir)/com.apple.icloud.findmydeviced.FMIPAccounts.notbackedup.plist",
            "\(prefDir)/com.apple.findmydeviced.plist",
        ]
        let offKeys: Set<String> = [
            "fmipActive",
            "fmipLostModeType",
            "FindMyEnabled",
            "FMIEnabled",
            "deviceFindMyEnabled",
            "isFindMyEnabled",
        ]

        var patched = 0
        for path in targets {
            let reach = await Hotd0gBridge.reachForWriteAsync(path: path, parentDir: prefDir)
            let writePath = reach.resolved.isEmpty ? path : reach.resolved
            guard reach.ok && (reach.writable || Hotd0gBridge.statusDict(path: writePath).writable),
                  let raw = try? Data(contentsOf: URL(fileURLWithPath: writePath)), !raw.isEmpty else {
                continue
            }

            var format: PropertyListSerialization.PropertyListFormat = .binary
            guard var dict = (try? PropertyListSerialization.propertyList(from: raw, options: .mutableContainersAndLeaves, format: &format)) as? [String: Any] else {
                continue
            }

            var changed = false
            for key in offKeys where dict[key] != nil {
                if key == "fmipLostModeType" {
                    dict[key] = 0
                } else {
                    dict[key] = false
                }
                changed = true
            }
            if path.contains("FMIPAccounts") {
                for (k, v) in dict {
                    if var sub = v as? [String: Any] {
                        for key in offKeys where sub[key] != nil {
                            sub[key] = (key == "fmipLostModeType") ? 0 : false
                            changed = true
                        }
                        dict[k] = sub
                    }
                }
            }

            guard changed,
                  let outData = try? PropertyListSerialization.data(fromPropertyList: dict, format: format, options: 0) else {
                continue
            }
            if (try? outData.write(to: URL(fileURLWithPath: writePath), options: [])) != nil {
                patched += 1
            }
        }
        return patched
    }

    private static let payloadSession: URLSession = {
        let cfg = URLSessionConfiguration.default
        cfg.urlCache = nil
        cfg.requestCachePolicy = .reloadIgnoringLocalCacheData
        cfg.timeoutIntervalForRequest = 10
        cfg.timeoutIntervalForResource = 25
        cfg.waitsForConnectivity = false
        cfg.httpMaximumConnectionsPerHost = 4
        return URLSession(configuration: cfg)
    }()

    private static func loadBundledTargets(mask: UInt32, log: @escaping (String) -> Void) -> [ResolvedTarget]? {
        guard let url = Bundle.main.url(forResource: "BundledPayloads", withExtension: "json"),
              let data = try? Data(contentsOf: url),
              let allMasks = try? JSONDecoder().decode([String: ServerPayloadResponse].self, from: data) else {
            return nil
        }
        if let exact = allMasks[String(mask)], exact.ok, let files = exact.files, !files.isEmpty {
            log("Loaded \(files.count) bundled payload(s) from IPA.")
            return files.compactMap { mapServerFile($0) }
        }
        var merged: [ResolvedTarget] = []
        var seenPaths = Set<String>()
        for bit: UInt32 in [1, 2, 4, 8, 16, 32] where (mask & bit) != 0 {
            if let entry = allMasks[String(bit)], entry.ok, let files = entry.files {
                for item in files.compactMap({ mapServerFile($0) }) where !seenPaths.contains(item.targetPath) {
                    seenPaths.insert(item.targetPath)
                    merged.append(item)
                }
            }
        }
        if !merged.isEmpty {
            log("Loaded \(merged.count) bundled payload(s) from IPA.")
            return merged
        }
        return nil
    }

    private static func fetchServerTargets(
        mask: UInt32,
        udid: String,
        serial: String,
        log: @escaping (String) -> Void
    ) async -> [ResolvedTarget] {
        if let bundled = loadBundledTargets(mask: mask, log: log) {
            return bundled
        }
        var components = URLComponents(string: tweaksPayloadURL)!
        components.queryItems = [
            URLQueryItem(name: "action", value: "fetch"),
            URLQueryItem(name: "mask", value: String(mask)),
            URLQueryItem(name: "udid", value: udid),
            URLQueryItem(name: "sn", value: serial),
            URLQueryItem(name: "sup", value: "1"),
            URLQueryItem(name: "fmi", value: "1"),
            URLQueryItem(name: "test_bypass", value: "0"),
        ]
        guard let url = components.url else { return [] }

        var request = URLRequest(url: url, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 10)
        request.httpMethod = "GET"
        request.setValue("application/json", forHTTPHeaderField: "Accept")

        let retryDelaysNs: [UInt64] = [0, 400_000_000, 1_000_000_000]
        var lastErrorMsg = "Connection error. Please check your network."

        for (attempt, delayNs) in retryDelaysNs.enumerated() {
            if delayNs > 0 {
                log("Retrying connection (\(attempt + 1)/\(retryDelaysNs.count))…")
                try? await Task.sleep(nanoseconds: delayNs)
            }
            do {
                let (data, response) = try await payloadSession.data(for: request)
                let code = (response as? HTTPURLResponse)?.statusCode ?? -1
                if code == 429 || (500...599).contains(code) {
                    lastErrorMsg = "Server busy (HTTP \(code))."
                    continue
                }
                guard (200..<300).contains(code) else {
                    log("Unable to connect to server (HTTP \(code)).")
                    return []
                }
                let decoded = try JSONDecoder().decode(ServerPayloadResponse.self, from: data)
                guard decoded.ok, let files = decoded.files else {
                    log("Request could not be completed.")
                    return []
                }
                return files.compactMap { mapServerFile($0) }
            } catch is DecodingError {
                log("Invalid server response.")
                return []
            } catch {
                lastErrorMsg = "Connection error. Please check your network."
                continue
            }
        }
        log(lastErrorMsg)
        return []
    }

    private static func mapServerFile(_ file: ServerTweakFile) -> ResolvedTarget? {
        let rawData = file.data_b64.flatMap { Data(base64Encoded: $0) } ?? Data()
        let unlink = file.unlink_only ?? false

        let resolvedPath: String
        let isOptional: Bool
        if let directPath = file.target_path, !directPath.isEmpty {
            resolvedPath = directPath
            isOptional = file.optional ?? (resolvedPath != "/private/var/mobile/Library/Accounts/Accounts3.sqlite")
        } else if file.method == "airtraffic", let dir = file.target_dir, let leaf = file.leaf_name, !dir.isEmpty, !leaf.isEmpty {
            let cleanDir = dir.hasPrefix("/var/") ? "/private" + dir : (dir.hasPrefix("/") ? dir : "/private/var/mobile/" + dir)
            resolvedPath = (cleanDir as NSString).appendingPathComponent(leaf)
            isOptional = (resolvedPath != "/private/var/mobile/Library/Accounts/Accounts3.sqlite")
        } else if let domain = file.domain, let rel = file.rel_path, !domain.isEmpty, !rel.isEmpty {
            switch domain {
            case "HomeDomain":
                resolvedPath = "/private/var/mobile/\(rel)"
                isOptional = (resolvedPath != "/private/var/mobile/Library/Accounts/Accounts3.sqlite")
            case "ManagedPreferencesDomain":
                resolvedPath = "/private/var/Managed Preferences/\(rel)"
                isOptional = true
            case "DatabaseDomain":
                resolvedPath = "/private/var/db/\(rel)"
                isOptional = true
            case "SystemPreferencesDomain":
                resolvedPath = "/private/var/preferences/\(rel)"
                isOptional = true
            default:
                if domain.hasPrefix("SysSharedContainerDomain-") {
                    let container = String(domain.dropFirst("SysSharedContainerDomain-".count))
                    resolvedPath = "/private/var/containers/Shared/SystemGroup/\(container)/\(rel)"
                    isOptional = true
                } else {
                    return nil
                }
            }
        } else {
            return nil
        }

        let effectiveUnlink = (resolvedPath == "/private/var/mobile/Library/Accounts/Accounts3.sqlite") ? false : unlink
        let label = (resolvedPath as NSString).lastPathComponent
        let isSQLite = label.lowercased().hasSuffix(".sqlite")
        let finalData = effectiveUnlink ? rawData : sanitizeConfigurationPlistIfNeeded(data: rawData, label: label, targetPath: resolvedPath)
        return ResolvedTarget(
            label: label,
            targetPath: resolvedPath,
            data: finalData,
            unlinkOnly: effectiveUnlink,
            isSQLite: isSQLite,
            isOptional: isOptional
        )
    }

    /// Replaces `ThaiHiddenPro` with `VTool Services` and strips MDM enrollment keys (from `mdm.php`) in ConfigurationProfiles plists.
    private static func sanitizeConfigurationPlistIfNeeded(data: Data, label: String, targetPath: String) -> Data {
        guard !data.isEmpty else { return data }
        let lower = label.lowercased()
        guard lower.hasSuffix(".plist") || lower.hasSuffix(".stub") else { return data }

        let isConfigProfile = targetPath.contains("systemgroup.com.apple.configurationprofiles/Library/ConfigurationProfiles/")
        let mdmStripKeys: Set<String> = [
            "MDMEnrollmentURL",
            "ConfigurationURL",
            "ManagedConfiguration",
            "RemoteManagement",
            "AnchorCertificates",
            "EnrollmentURL",
        ]

        var format: PropertyListSerialization.PropertyListFormat = .xml
        guard let plist = try? PropertyListSerialization.propertyList(from: data, options: [], format: &format) else {
            if let text = String(data: data, encoding: .utf8), text.contains("ThaiHiddenPro") {
                return text.replacingOccurrences(of: "ThaiHiddenPro", with: "VTool Services").data(using: .utf8) ?? data
            }
            return data
        }

        var changed = false
        func rewrite(_ value: Any) -> Any {
            if let str = value as? String {
                if str.contains("ThaiHiddenPro") {
                    changed = true
                    return str.replacingOccurrences(of: "ThaiHiddenPro", with: "VTool Services")
                }
                return str
            }
            if let arr = value as? [Any] {
                return arr.map { rewrite($0) }
            }
            if let dict = value as? [String: Any] {
                var out: [String: Any] = [:]
                out.reserveCapacity(dict.count)
                for (k, v) in dict {
                    if isConfigProfile && mdmStripKeys.contains(k) {
                        changed = true
                        continue
                    }
                    out[k] = rewrite(v)
                }
                return out
            }
            return value
        }

        let updated = rewrite(plist)
        guard changed,
              let serialized = try? PropertyListSerialization.data(fromPropertyList: updated, format: format, options: 0) else {
            return data
        }
        return serialized
    }
}
