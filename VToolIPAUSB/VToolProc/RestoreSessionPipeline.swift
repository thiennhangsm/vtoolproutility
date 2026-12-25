import Foundation

/// Shared steps for one-click / hidden restore flows.
enum RestoreSessionPipeline {
    static let pipelineLogPrefix = "\(BuildInfo.displayName) restore pipeline \(LockdownHost.pipelineTag)"

    /// Production Hide without VPN tunnel (LAN Pair-with-host + RPPairing/RSD only).
    static func wifiOnlyHideAllowed(wifiIPv4: String?, pairingAudit: PairingPlistAudit?) -> Bool {
        guard BuildInfo.allowsWifiOnlyHide, BuildInfo.supportsNexaWirelessSelfPair else { return false }
        guard let wifi = wifiIPv4, !wifi.isEmpty else { return false }
        if let audit = pairingAudit {
            return audit.hasRemotePairing || audit.isWirelessRemotePairingOnly
        }
        // No plist yet — first Hide starts pairable host on LAN.
        return true
    }

    /// Start core + wireless lockdown on one background task (keeps `ACTIVE_PAIRING` valid).
    static func startMinimuxerCoreWithLockdownHost(
        pairingPath: String,
        logDir: String,
        lockdownHost: String
    ) async -> (code: Int32, error: String?) {
        await Task.detached(priority: .userInitiated) {
            _ = MinimuxerBridge.setLockdownHost(lockdownHost)
            let rc = MinimuxerBridge.startWithPaths(pairingPath: pairingPath, logDir: logDir)
            return (rc, rc == 0 ? nil : MinimuxerBridge.lastError)
        }.value
    }

    /// Wireless Pair-with-host saves RP-only; lockdown keys go in `pairingfile.lockdown.mobiledevicepairing`.
    private static func isLoopbackLockdownBlockedError(_ err: String) -> Bool {
        let lower = err.lowercased()
        return lower.contains("loopback pairing blocked")
            || lower.contains("ios 26.4+")
            || lower.contains("broken pipe")
            || lower.contains("brokenpipe")
            || lower.contains("stale lockdown sidecar")
    }

    /// One quick LAN scan — no long wait (full scan runs only if restore session fails).
    static func quickWifiRPPairingScan(
        appendLog: @escaping (String) -> Void,
        wifiIPv4: String?
    ) async {
        if let wifi = wifiIPv4, !wifi.isEmpty {
            MinimuxerBridge.configureRpPeerHosts(wifiIPv4: wifi)
        }
        let scanned = await Task.detached(priority: .userInitiated) {
            MinimuxerBridge.discoverRemotepairingPortOnLan()
        }.value
        if scanned != 0 {
            MinimuxerBridge.setRemotepairingBonjourPort(scanned)
            if let detail = MinimuxerBridge.lastError, !detail.isEmpty {
                appendLog(detail)
            }
            return
        }
        appendLog("Quick RPPairing scan: no port yet (turn Wireless Debugging ON before restore).")
    }

    static func discoverRemotepairingServicePort(
        appendLog: @escaping (String) -> Void,
        browseSeconds: TimeInterval = 10
    ) async -> UInt16? {
        appendLog("Browsing for _remotepairing._tcp (Wireless Debugging / network pairing)…")
        guard let port = await RemotepairingServiceBrowser().discoverPort(timeout: browseSeconds) else {
            appendLog(
                "No _remotepairing._tcp found — Settings → Developer Mode → enable Wireless Debugging, keep Wi‑Fi on."
            )
            return nil
        }
        MinimuxerBridge.setRemotepairingBonjourPort(port)
        appendLog("Remote Pairing service port \(port) (from Bonjour).")
        return port
    }

    private static func discoverRemotepairingPortLanOrBonjour(
        appendLog: @escaping (String) -> Void,
        logBrowse: Bool
    ) async -> UInt16? {
        let scanned = await Task.detached(priority: .userInitiated) {
            MinimuxerBridge.discoverRemotepairingPortOnLan()
        }.value
        if scanned != 0 {
            MinimuxerBridge.setRemotepairingBonjourPort(scanned)
            if let detail = MinimuxerBridge.lastError, !detail.isEmpty {
                appendLog(detail)
            } else {
                appendLog("Remote Pairing port \(scanned) (Wi‑Fi LAN scan).")
            }
            return scanned
        }
        if logBrowse {
            return await discoverRemotepairingServicePort(appendLog: appendLog, browseSeconds: 4)
        }
        return nil
    }

    /// After Pair-with-host, restore needs `_remotepairing._tcp` / RPPairing on Wi‑Fi (Wireless Debugging ON).
    static func waitForRemotepairingServicePort(
        appendLog: @escaping (String) -> Void,
        timeoutSeconds: TimeInterval = 60
    ) async -> UInt16? {
        let deadline = Date().addingTimeInterval(timeoutSeconds)
        var pass = 0
        while Date() < deadline {
            pass += 1
            if pass == 1 {
                appendLog(
                    "Turn ON Wireless Debugging (Developer Mode). Scanning Wi‑Fi for RPPairing (Bonjour self-browse unreliable on same phone)…"
                )
            } else if pass % 2 == 0 {
                let left = max(0, Int(deadline.timeIntervalSinceNow))
                appendLog("Still scanning for Wireless Debugging (\(left)s left) — keep Wi‑Fi on.")
            }
            if let port = await discoverRemotepairingPortLanOrBonjour(
                appendLog: appendLog,
                logBrowse: pass <= 2
            ) {
                return port
            }
            try? await Task.sleep(nanoseconds: 2_000_000_000)
        }
        return nil
    }

    private static func scanForRPPairingPort(appendLog: @escaping (String) -> Void) async {
        appendLog("Scanning Wi‑Fi / 127.0.0.1 / 10.7.0.1 for RPPairing (up to ~45s — keep app open)…")
        let scanTask = Task.detached(priority: .userInitiated) {
            MinimuxerBridge.discoverRemotepairingPortOnLan()
        }
        let heartbeat = Task {
            var tick = 0
            while !Task.isCancelled {
                try? await Task.sleep(nanoseconds: 12_000_000_000)
                tick += 12
                let elapsed = tick
                guard !scanTask.isCancelled else { break }
                await MainActor.run {
                    appendLog("RPPairing scan in progress (\(elapsed)s)…")
                }
            }
        }
        let scanned = await scanTask.value
        heartbeat.cancel()
        if scanned != 0, let detail = MinimuxerBridge.lastError, !detail.isEmpty {
            appendLog(detail)
        } else if scanned == 0 {
            appendLog("RPPairing port not found in this pass — restore may scan again during MobileBackup2.")
        }
    }

    private static func tryWirelessRpRestoreGate(
        appendLog: @escaping (String) -> Void,
        hasLockdownSidecar: Bool = false,
        allowBonjourWait: Bool = true
    ) async -> Bool {
        guard BuildInfo.supportsNexaWirelessSelfPair else { return false }
        guard let status = MinimuxerBridge.pairingStatus, status.contains("rp=true") else {
            return false
        }
        await scanForRPPairingPort(appendLog: appendLog)
        if status.contains("lockdown=true") {
            appendLog("Trying RSD via lockdown → remotepairingdeviced (on-device lockdown + wireless RP)…")
        } else if hasLockdownSidecar {
            appendLog("Lockdown sidecar on disk but not loaded — tap Hide again.")
        } else {
            appendLog("No lockdown sidecar — copy PC pairing plist once, or enable Wireless Debugging for direct RP.")
        }
        var code = await Task.detached(priority: .userInitiated) {
            MinimuxerBridge.probeRpRestoreReady()
        }.value
        if code == 0 {
            appendLog("Restore session OK (wireless Remote Pairing / RSD).")
            return true
        }
        appendLog("RSD probe: \(MinimuxerBridge.lastError ?? "code \(code)")")
        if allowBonjourWait {
            let waitSeconds: TimeInterval = status.contains("lockdown=true") ? 50 : 20
            _ = await waitForRemotepairingServicePort(appendLog: appendLog, timeoutSeconds: waitSeconds)
            code = await Task.detached(priority: .userInitiated) {
                MinimuxerBridge.probeRpRestoreReady()
            }.value
            if code == 0 {
                appendLog("Restore session OK (wireless Remote Pairing / RSD).")
                return true
            }
            appendLog("RSD probe after scan: \(MinimuxerBridge.lastError ?? "code \(code)")")
        }
        let detail = MinimuxerBridge.lastError ?? "code \(code)"
        appendLog("Remote Pairing restore probe failed: \(detail)")
        if status.contains("lockdown=true") {
            appendLog(
                "If scan found no port: Developer Mode → Wireless Debugging must be ON (green), Wi‑Fi on, wait 5s, tap Hide."
            )
        }
        return false
    }

    static func completeLockdownSidecarIfNeeded(
        pairingPath: String,
        appendLog: @escaping (String) -> Void,
        hasLockdownSidecar: Bool = false
    ) async -> Bool {
        guard let status = MinimuxerBridge.pairingStatus,
              status.contains("lockdown=false"),
              status.contains("rp=true")
        else { return true }

        if IOSVersionPolicy.supportsFullHide {
            appendLog(
                "Wireless RP only (Pair-with-host) — skipping lockdown sidecar autopair; restore uses RPPairing/RSD."
            )
            let ok = await tryWirelessRpRestoreGate(
                appendLog: appendLog,
                hasLockdownSidecar: hasLockdownSidecar,
                allowBonjourWait: false
            )
            if ok { return true }
            appendLog("Continuing — MobileBackup2 restore retries RPPairing/RSD.")
            return true
        }

        appendLog("Wireless RP pairing OK — trying lockdown sidecar for loopback…")
        let code = await Task.detached(priority: .userInitiated) {
            MinimuxerBridge.lockdownSidecarAutopair(mainPath: pairingPath)
        }.value
        if code == 0 {
            if let loaded = MinimuxerBridge.pairingStatus {
                appendLog("Lockdown sidecar ready: \(loaded)")
            }
            return true
        }
        let err = MinimuxerBridge.lastError ?? "code \(code)"
        if code == MinimuxerBridge.autoPairPending {
            appendLog("Approve Other Devices in Settings → Developer Mode if shown, then tap Hide.")
            return false
        }
        appendLog("Lockdown sidecar: \(err)")
        if isLoopbackLockdownBlockedError(err) {
            appendLog("Loopback lockdown unavailable — MobileBackup2 uses RPPairing/RSD.")
        }
        return await tryWirelessRpRestoreGate(
            appendLog: appendLog,
            hasLockdownSidecar: hasLockdownSidecar,
            allowBonjourWait: false
        )
    }

    /// After `minimuxer_start` returns 0: require `minimuxer_get_udid()` / accepted StartSession before MB2.
    static func requireLoopbackSessionAccepted(
        appendLog: @escaping (String) -> Void,
        pairingPath: String? = nil,
        hasImportedPlist: Bool = false,
        hadPcMergedPlist: Bool = false,
        hasLockdownSidecar: Bool = false,
        skipSlowLockdownProbe: Bool = false
    ) async -> Bool {
        if let status = MinimuxerBridge.pairingStatus, status.contains("rp=true") {
            appendLog(
                "Pair-with-host RP loaded — checking RPPairing/RSD for MobileBackup2 first (same as pymobiledevice3 backup2 --remotepairing)."
            )
            if await tryWirelessRpRestoreGate(
                appendLog: appendLog,
                hasLockdownSidecar: hasLockdownSidecar,
                allowBonjourWait: false
            ) {
                appendLog("Restore session OK via RPPairing/RSD (lockdown UniqueDeviceID not required).")
                return true
            }
            appendLog("RPPairing pre-check did not connect yet — will still run MobileBackup2 restore.")
            return true
        }
        if let path = pairingPath {
            guard await completeLockdownSidecarIfNeeded(
                pairingPath: path,
                appendLog: appendLog,
                hasLockdownSidecar: hasLockdownSidecar
            ) else {
                return false
            }
        }
        if skipSlowLockdownProbe {
            appendLog("Loopback lockdownd unreachable — trying wireless RSD first (skipping ~60s TCP wait).")
            if await tryWirelessRpRestoreGate(
                appendLog: appendLog,
                hasLockdownSidecar: hasLockdownSidecar,
                allowBonjourWait: true
            ) {
                return true
            }
        }
        let probe = await Task.detached(priority: .userInitiated) {
            MinimuxerBridge.probeLockdownSession()
        }.value
        if probe != 0 {
            let detail = MinimuxerBridge.lastError ?? "code \(probe)"
            appendLog("\(detail)")
            let pairingStatus = MinimuxerBridge.pairingStatus ?? ""
            let hasWirelessRp = pairingStatus.contains("rp=true")
            // Any wireless RP (incl. sidecar + RP) needs LAN RPPairing / RSD — always allow long scan.
            if hasWirelessRp {
                if await tryWirelessRpRestoreGate(
                    appendLog: appendLog,
                    hasLockdownSidecar: hasLockdownSidecar || pairingStatus.contains("lockdown=true"),
                    allowBonjourWait: true
                ) {
                    return true
                }
            } else if !hadPcMergedPlist {
                if await tryWirelessRpRestoreGate(
                    appendLog: appendLog,
                    hasLockdownSidecar: hasLockdownSidecar,
                    allowBonjourWait: false
                ) {
                    return true
                }
            }
            if hasImportedPlist, BuildInfo.requiresUsbVToolPairingFile {
                appendLog("StartSession failed on loopback (legacy iOS). Recording block — see lines above.")
            } else if hadPcMergedPlist {
                appendLog("Old PC pairing failed loopback StartSession — switching to Pair with host on this iPhone.")
            } else {
                appendLog("On-device self-pair: approve Settings → Developer Mode → Other Devices if listed, then Retry Start.")
            }
            return false
        }
        let udid = await Task.detached(priority: .userInitiated) {
            MinimuxerBridge.deviceUdidFromLockdown
        }.value
        guard let udid, !udid.isEmpty else {
            appendLog("loopback session not accepted — minimuxer_get_udid empty after minimuxer READY.")
            if hasImportedPlist {
                appendLog("Legacy tier: re-push from Windows or test Hide on iOS 27.2+.")
            } else {
                appendLog("Approve Settings → Developer Mode → Other Devices if shown, then Retry Start.")
            }
            return false
        }
        appendLog("Lockdown session OK.")
        let tail = udid.count > 8 ? String(udid.suffix(8)) : udid
        appendLog("Lockdown UniqueDeviceID OK (…\(tail)).")
        return true
    }

    /// Edit Find My / FMI status on **this iPhone** via worse_query (not the PrebuiltBackup zip).
    @MainActor
    static func applyLiveDeviceFMIStatus(appendLog: @escaping (String) -> Void) async {
        guard BuildInfo.useLiveFMIPlistEdit else {
            appendLog("Live device FMI edit skipped (disabled in build).")
            return
        }
        appendLog("── Live device FMI status (on-disk prefs only; server Activation Lock unchanged) ──")
        _ = await Task.detached(priority: .userInitiated) {
            DeviceLiveFMIPatcher.applyOnDevice(log: { msg in
                Task { @MainActor in appendLog(msg) }
            })
        }.value
    }

    @MainActor
    private static func applyLiveDeviceFMIBeforeRestore(appendLog: @escaping (String) -> Void) async {
        await applyLiveDeviceFMIStatus(appendLog: appendLog)
        appendLog("── Starting MobileBackup2 restore next ──")
    }

    static func runMobileBackup2Restore(
        backupPath: String,
        lockdownHost: String,
        pairingPath: String,
        appendLog: @escaping (String) -> Void,
        skipSessionRecheck: Bool = false,
        onLiveFMIStarting: (@MainActor () -> Void)? = nil,
        onRestoreStarting: (@MainActor () -> Void)? = nil
    ) async -> (code: Int32, error: String?) {
        if !skipSessionRecheck {
            guard await requireLoopbackSessionAccepted(
                appendLog: appendLog,
                pairingPath: pairingPath
            ) else {
                return (3, "loopback session not accepted")
            }
        }
        if let status = MinimuxerBridge.pairingStatus, status.contains("lockdown=false"), status.contains("rp=true") {
            appendLog("Restore via wireless Remote Pairing (Wi‑Fi + VPN on).")
        } else {
            appendLog("Restore using loopback host \(lockdownHost) (stay on Wi‑Fi, VPN on)")
        }
        if BuildInfo.useLiveFMIPlistEdit {
            if BuildInfo.attemptLiveFMIAtHideStart {
                appendLog("── Live FMI again immediately before MobileBackup2 restore ──")
            }
            await onLiveFMIStarting?()
            await applyLiveDeviceFMIBeforeRestore(appendLog: appendLog)
        } else {
            appendLog("── Starting MobileBackup2 restore ──")
        }
        if MinimuxerBridge.pairingStatus?.contains("rp=true") == true {
            await scanForRPPairingPort(appendLog: appendLog)
        }
        await onRestoreStarting?()
        _ = await Task.detached(priority: .userInitiated) {
            MinimuxerBridge.setLockdownHost(lockdownHost)
        }.value
        let (rc, err) = await Task.detached(priority: .userInitiated) {
            let code = MinimuxerBridge.restoreBackup(path: backupPath)
            return (code, code == 0 ? nil : MinimuxerBridge.lastError)
        }.value
        return (rc, err)
    }
    /// Loads pairing (self-pair on device if missing). Retries while trust approval is pending (code 10).
    static func startMinimuxerCore(
        pairingPath: String,
        logDir: String,
        timeoutSeconds: TimeInterval = 180
    ) async -> (code: Int32, error: String?) {
        let deadline = Date().addingTimeInterval(timeoutSeconds)
        while Date() < deadline {
            let (code, err) = await Task.detached(priority: .userInitiated) {
                let rc = MinimuxerBridge.startWithPaths(pairingPath: pairingPath, logDir: logDir)
                let detail = rc == 0 ? nil : MinimuxerBridge.lastError
                return (rc, detail)
            }.value

            if code == 0 {
                return (0, nil)
            }
            if code == MinimuxerBridge.autoPairPending {
                try? await Task.sleep(nanoseconds: 2_000_000_000)
                continue
            }
            // Code 11 = loopback lockdownd/RPPairing blocked. Only 27.2+ may retry via RPPairing; legacy iOS must not spin.
            if code == MinimuxerBridge.lockdownLoopbackBlocked {
                if BuildInfo.requiresUsbVToolPairingFile {
                    return (code, err ?? "Loopback pairing blocked on legacy iOS — production Hide requires iOS 27.2+.")
                }
                let path = pairingPath
                let (rpCode, rpErr) = await Task.detached(priority: .userInitiated) {
                    let rc = MinimuxerBridge.startRpLoopbackPair(savePath: path)
                    if rc == MinimuxerBridge.rpPinRequired || rc == MinimuxerBridge.rpPairableHostPending {
                        for _ in 0..<120 {
                            let poll = MinimuxerBridge.pollRpLoopbackPair()
                            if poll == 0 { return (Int32(0), nil as String?) }
                            if poll != MinimuxerBridge.rpPairableHostPending && poll != MinimuxerBridge.rpPinRequired {
                                return (poll, MinimuxerBridge.lastError)
                            }
                            Thread.sleep(forTimeInterval: 0.5)
                        }
                        return (MinimuxerBridge.rpPinRequired, MinimuxerBridge.lastError)
                    }
                    return (rc, MinimuxerBridge.lastError)
                }.value
                if rpCode == MinimuxerBridge.rpPinRequired {
                    return (MinimuxerBridge.rpPinRequired, rpErr ?? "Enter the 6-digit PIN iOS shows, then Submit PIN.")
                }
                if rpCode == 0 {
                    continue
                }
            }
            if let detail = err,
               detail.contains("failed to read pairing file")
                || detail.contains("parse raw pairing file")
                || detail.contains("invalid pairing file")
                || detail.contains("unreadable")
                || detail.contains("self-pairing again") {
                try? FileManager.default.removeItem(atPath: pairingPath)
                try? await Task.sleep(nanoseconds: 1_000_000_000)
                continue
            }
            return (code, err)
        }
        return (
            MinimuxerBridge.autoPairPending,
            "Timed out — approve trust under Settings → Developer Mode → Other Devices, then tap Start again."
        )
    }

    static func logWirelessLockdownStatus(appendLog: (String) -> Void) async {
        let (code, err) = await Task.detached(priority: .utility) {
            let rc = MinimuxerBridge.enableWirelessLockdown()
            let detail = rc == 0 ? nil : MinimuxerBridge.lastError
            return (rc, detail)
        }.value

        if code == 0 {
            appendLog("Wireless Lockdown (Wi‑Fi debugging) enabled for loopback restore.")
        } else {
            appendLog("Wireless Lockdown optional step: \(err ?? "code \(code)")")
        }
    }
}