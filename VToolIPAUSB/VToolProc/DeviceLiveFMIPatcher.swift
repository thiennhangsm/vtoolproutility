import Foundation

/// Live Find My **local cache** edit via [worse_finder](https://github.com/melvinsh/worse_finder)-style `wq_grant` per container UUID.
/// Does not change server-side Activation Lock.
enum DeviceLiveFMIPatcher {
    private static let metadataPlist = ".com.apple.mobile_container_manager.metadata.plist"

    /// Application tree is huge — use LaunchServices for fmip bundles; pathleak daemon + system group only.
    private static let pathleakParents = [
        "/private/var/mobile/Containers/Data/InternalDaemon",
        "/private/var/containers/Shared/SystemGroup",
    ]

    private static let fmipBundleIDs = [
        "com.apple.icloud.fmipd",
        "com.apple.findmydeviced",
        "com.apple.fmipd",
        "com.apple.findmy.findmylocateagent",
        "com.apple.findmy",
    ]

    private static let findMyIdentifierHints = [
        "com.apple.findmydeviced",
        "com.apple.icloud.fmipd",
        "com.apple.fmipd",
        "com.apple.searchpartyd",
        "systemgroup.com.apple.icloud.findmydevice.managed",
        "group.com.apple.findmy",
        "group.com.apple.icloud.findmy",
        "com.apple.findmy",
        "com.apple.AccountSettings",
        "com.apple.Preferences",
        "com.apple.settings",
        "com.apple.icloud",
        "com.apple.CloudKit",
        "com.apple.appleaccount",
    ]

    private static let preferenceFileNameHints = [
        "fmip", "findmy", "FMIP", "fmi", "fmi.status", "status.device",
    ]

    private static let offKeys: Set<String> = [
        "fmipActive",
        "fmipLostModeType",
        "FindMyEnabled",
        "FMIEnabled",
        "deviceFindMyEnabled",
        "isFindMyEnabled",
        "cloudKitDotMacPrivacyAcknowledged",
    ]

    private static let managedFindMyHint = "systemgroup.com.apple.icloud.findmydevice.managed"
    private static let fmiStatusDeviceRel = "Library/Preferences/fmi.status.device.plist"

    /// `progress` receives values in 0…1 (FMI sub-step only).
    @discardableResult
    static func applyOnDevice(
        log: @escaping (String) -> Void,
        progress: ((Double, String) -> Void)? = nil
    ) -> Bool {
        guard BuildInfo.useLiveFMIPlistEdit else { return false }
        let group = BuildInfo.worseQueryAppGroup
        guard !group.isEmpty else {
            log("Live FMI: App Group missing — need group.com.vtool.hidden.")
            return false
        }
        guard let appGroupRoot = FileManager.default.containerURL(forSecurityApplicationGroupIdentifier: group) else {
            log("Live FMI: App Group \(group) not usable — reinstall via AltStore/SideStore or signed entitlements.")
            return false
        }
        log("Live FMI: App Group container OK → \(appGroupRoot.path)")

        log("Live FMI: worse_finder scan — pathleak + wq_grant per UUID (not parent paths).")
        progress?(0.02, "Scanning container paths…")
        let containers = collectContainerPaths(log: log, progress: progress)
        log("Live FMI: \(containers.count) container path(s) to probe.")
        progress?(0.35, "Opening \(containers.count) containers…")

        var patchedFiles = 0
        var grantedCount = 0
        var grantedDaemon = false
        var grantFailSamples = 0
        let sorted = containers.sorted()
        let total = max(sorted.count, 1)
        var index = 0

        for containerPath in sorted {
            index += 1
            if index % 4 == 0 || index == total {
                let frac = 0.35 + (0.60 * Double(index) / Double(total))
                progress?(frac, "Find My patch \(index)/\(total)…")
            }
            let handle = wqGrantContainer(path: containerPath, group: group, log: log, quiet: true)
            guard handle >= 0 else {
                if grantFailSamples < 4 {
                    let err = wq_last_error() ?? "unknown"
                    log("Live FMI: grant \(containerPath.split(separator: "/").last ?? "?") → \(explainGrant(handle)) (\(err))")
                    grantFailSamples += 1
                }
                continue
            }
            grantedCount += 1
            if containerPath.contains("InternalDaemon") { grantedDaemon = true }
            defer { wq_release(handle) }

            let url = URL(fileURLWithPath: containerPath, isDirectory: true)
            let id = wq_container_identifier(containerPath) ?? containerIdentifier(for: url) ?? ""
            let isFindMy = matchesFindMy(id) || fmipBundleIDs.contains { id == $0 }
            if isFindMy { log("Live FMI: target \(id.isEmpty ? containerPath : id)") }
            patchedFiles += patchTree(
                container: url,
                identifier: id,
                contentScanAllPlists: true,
                log: log,
                verbose: isFindMy
            )
        }

        log("Live FMI: granted \(grantedCount) / \(containers.count) container(s).")
        if grantedCount == 0 {
            log("Live FMI: no wq_grant succeeded — need App Group entitlements (AltStore/SideStore-style).")
            return false
        }
        if patchedFiles == 0 {
            if grantedDaemon, fmipCacheAlreadyOff(group: group, log: log) {
                log("Live FMI: Find My local cache already off (no plist changes needed).")
                return true
            }
            if !grantedDaemon {
                log("Live FMI: could not grant any InternalDaemon UUID — fmipd prefs usually live there.")
            } else {
                log("Live FMI: granted daemon/system containers but no plist had patchable FMI keys.")
            }
            return false
        }
        progress?(1.0, "Find My patch complete")
        log("Live FMI: patched \(patchedFiles) plist(s) (local cache only).")
        return true
    }

    private static func collectContainerPaths(
        log: @escaping (String) -> Void,
        progress: ((Double, String) -> Void)? = nil
    ) -> Set<String> {
        var paths = Set<String>()
        let baseline = max(wq_baseline_inode(), 200_000)
        let inodeLimit = min(baseline + 120_000, 1_200_000)
        log("Live FMI: pathleak inode cap \(inodeLimit) (fast scan).")

        let parents = pathleakParents
        for (i, parent) in parents.enumerated() {
            let leakFrac = 0.05 + (0.25 * Double(i) / Double(max(parents.count, 1)))
            progress?(leakFrac, "Pathleak \(parent.split(separator: "/").last ?? "…")…")
            guard let leaked = wq_pathleak(parent, inodeLimit) as? [String], !leaked.isEmpty else {
                log("Live FMI: pathleak \(parent) → 0.")
                continue
            }
            log("Live FMI: pathleak \(parent) → \(leaked.count).")
            for p in leaked { paths.insert(p) }
        }

        for bundleID in fmipBundleIDs {
            guard let container = wq_ls_container(bundleID) as String?, !container.isEmpty else { continue }
            paths.insert(container)
            log("Live FMI: LaunchServices \(bundleID) → \(container)")
        }
        return paths
    }

    private static func wqGrantContainer(
        path: String,
        group: String,
        log: @escaping (String) -> Void,
        quiet: Bool
    ) -> Int64 {
        var handle = wq_grant(path, group, false)
        if handle >= 0 { return handle }
        handle = wq_grant(path, group, true)
        if handle >= 0 { return handle }
        if !quiet {
            let err = wq_last_error() ?? "unknown"
            log("Live FMI: wq_grant \(path) → \(explainGrant(handle)) \(err)")
        }
        return handle
    }

    private static func matchesFindMy(_ identifier: String) -> Bool {
        let lower = identifier.lowercased()
        return findMyIdentifierHints.contains { lower.contains($0.lowercased()) }
            || lower.contains("findmy") || lower.contains("fmip")
    }

    private static func containerIdentifier(for container: URL) -> String? {
        let metaURL = container.appendingPathComponent(metadataPlist)
        if let data = try? Data(contentsOf: metaURL),
           let dict = try? PropertyListSerialization.propertyList(from: data, format: nil) as? [String: Any] {
            for key in ["MCMMetadataIdentifier", "MCMMetadataIdentity", "identifier"] {
                if let s = dict[key] as? String, !s.isEmpty { return s }
            }
        }
        return xattrIdentifier(path: container.path)
    }

    private static func xattrIdentifier(path: String) -> String? {
        var buf = [CChar](repeating: 0, count: 512)
        let len = getxattr(path, "com.apple.containermanager.identifier", &buf, 511, 0, 0)
        guard len > 0 else { return nil }
        return String(cString: buf)
    }

    private static func patchTree(
        container: URL,
        identifier: String,
        contentScanAllPlists: Bool,
        log: @escaping (String) -> Void,
        verbose: Bool = false
    ) -> Int {
        let subdirs = ["Library/Preferences", "Library/Caches", "Library/internal", "Library"]
        var n = 0
        for sub in subdirs {
            let dir = container.appendingPathComponent(sub, isDirectory: true)
            guard let files = try? FileManager.default.contentsOfDirectory(
                at: dir,
                includingPropertiesForKeys: nil,
                options: [.skipsHiddenFiles]
            ) else { continue }
            for file in files where file.pathExtension == "plist" {
                if file.lastPathComponent.lowercased() == "data_ark.plist" { continue }
                let byName = shouldConsider(plistURL: file)
                if contentScanAllPlists {
                    if patchPlistFileIfFMIContent(file, log: log, verbose: verbose) { n += 1 }
                } else if byName, patchPlistFileIfFMIContent(file, log: log, verbose: true) {
                    n += 1
                }
            }
        }
        if identifier.lowercased().contains(managedFindMyHint.lowercased()) {
            if ensureFMIStatusDevicePlist(container: container, log: log) { n += 1 }
        }
        return n
    }

    private static func ensureFMIStatusDevicePlist(container: URL, log: @escaping (String) -> Void) -> Bool {
        let url = container.appendingPathComponent(fmiStatusDeviceRel)
        let fm = FileManager.default
        try? fm.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
        if fm.fileExists(atPath: url.path), patchPlistFileIfFMIContent(url, log: log, verbose: true) {
            return true
        }
        let payload: [String: Any] = [
            "fmi.status": "off",
            "status": "off",
            "FindMyEnabled": 0,
            "fmipActive": 0,
            "fmipLostModeType": 0,
            "deviceFindMyEnabled": 0,
        ]
        guard let out = try? PropertyListSerialization.data(fromPropertyList: payload, format: .binary, options: 0),
              (try? out.write(to: url, options: .atomic)) != nil
        else { return false }
        log("Live FMI: wrote \(url.path)")
        return true
    }

    private static func shouldConsider(plistURL: URL) -> Bool {
        let name = plistURL.lastPathComponent.lowercased()
        return preferenceFileNameHints.contains { name.contains($0.lowercased()) }
            || name == "fmipstateinfo.plist"
    }

    /// Patch only when plist body contains FMI/fmip-related keys (safe broad scan).
    private static func patchPlistFileIfFMIContent(
        _ url: URL,
        log: @escaping (String) -> Void,
        verbose: Bool
    ) -> Bool {
        guard let data = try? Data(contentsOf: url),
              let root = try? PropertyListSerialization.propertyList(from: data, format: nil)
        else { return false }

        let hasSignal: Bool
        if let dict = root as? [String: Any] {
            hasSignal = dictionaryContainsFMISignals(dict) || shouldConsider(plistURL: url)
        } else {
            hasSignal = shouldConsider(plistURL: url)
        }
        guard hasSignal else { return false }

        var mutable = root
        var changed = false
        if var dict = mutable as? [String: Any] {
            changed = patchDictionary(&dict)
            mutable = dict
        } else if var array = mutable as? [[String: Any]] {
            for i in array.indices {
                var d = array[i]
                if patchDictionary(&d) { changed = true; array[i] = d }
            }
            mutable = array
        }

        guard changed,
              let out = try? PropertyListSerialization.data(fromPropertyList: mutable, format: .binary, options: 0),
              (try? out.write(to: url, options: .atomic)) != nil
        else { return false }

        if verbose {
            log("Live FMI: patched \(url.path)")
        } else {
            log("Live FMI: patched (content) \(url.lastPathComponent) in \(url.deletingLastPathComponent().lastPathComponent)")
        }
        return true
    }

    private static func dictionaryContainsFMISignals(_ dict: [String: Any]) -> Bool {
        for (key, value) in dict {
            let lower = key.lowercased()
            if offKeys.contains(key) { return true }
            if lower.contains("fmip") || lower.contains("findmy") || lower == "fmi.status" { return true }
            if key == "fmi.status" { return true }
            if let nested = value as? [String: Any], dictionaryContainsFMISignals(nested) { return true }
        }
        return false
    }

    private static func patchDictionary(_ dict: inout [String: Any]) -> Bool {
        let hasContext = dictionaryContainsFMISignals(dict)
        var changed = false
        for key in dict.keys {
            if offKeys.contains(key) {
                if dict[key] as? Int != 0 || dict[key] as? Bool != false {
                    dict[key] = 0
                    changed = true
                }
            } else if key == "fmi.status" {
                if dict[key] as? String != "off" {
                    dict[key] = "off"
                    changed = true
                }
            } else if key == "status", hasContext {
                if dict[key] as? String != "off" {
                    dict[key] = "off"
                    changed = true
                }
            } else if var nested = dict[key] as? [String: Any] {
                if patchDictionary(&nested) { dict[key] = nested; changed = true }
            }
        }
        return changed
    }

      /// After a prior successful patch, plists may already be off — still treat as success for Hide.
    private static func fmipCacheAlreadyOff(group: String, log: @escaping (String) -> Void) -> Bool {
        let fm = FileManager.default
        let parent = "/private/var/mobile/Containers/Data/InternalDaemon"
        guard let dirs = wq_pathleak(parent, 500_000) as? [String] else { return false }
        for dir in dirs {
            var handle = wq_grant(dir, group, false)
            if handle < 0 { handle = wq_grant(dir, group, true) }
            guard handle >= 0 else { continue }
            defer { wq_release(handle) }
            let prefs = URL(fileURLWithPath: dir).appendingPathComponent("Library/Preferences")
            guard let names = try? fm.contentsOfDirectory(atPath: prefs.path) else { continue }
            for name in names where name.lowercased().contains("fmip") || name.lowercased().contains("fmi.status") {
                let url = prefs.appendingPathComponent(name)
                guard let data = try? Data(contentsOf: url),
                      let dict = try? PropertyListSerialization.propertyList(from: data, format: nil) as? [String: Any]
                else { continue }
                if plistIndicatesFMIOff(dict) {
                    log("Live FMI: verified off → \(name)")
                    return true
                }
            }
        }
        return false
    }

    private static func plistIndicatesFMIOff(_ dict: [String: Any]) -> Bool {
        if (dict["fmi.status"] as? String)?.lowercased() == "off" { return true }
        if (dict["status"] as? String)?.lowercased() == "off" { return true }
        let intOff: (Any?) -> Bool = { v in
            (v as? Int) == 0 || (v as? Bool) == false
        }
        if intOff(dict["fmipActive"]), intOff(dict["FindMyEnabled"]), intOff(dict["deviceFindMyEnabled"]) {
            return dictionaryContainsFMISignals(dict)
        }
        return false
    }

    private static func explainGrant(_ code: Int64) -> String {
        switch code {
        case -1: return "App Group missing"
        case -2: return "lib / xpc resolve failed"
        case -3: return "container query create failed"
        case -4: return "symlink failed"
        case -5: return "query rejected by containermanagerd"
        case -6: return "sandbox token refused"
        case -255: return "path does not exist"
        default: return "code \(code)"
        }
    }
}

private extension String {
    func deletingLastPathComponent() -> String {
        (self as NSString).deletingLastPathComponent
    }
}