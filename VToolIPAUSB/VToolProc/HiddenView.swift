import SwiftUI

struct HiddenView: View {
    @StateObject private var loop = LoopbackMonitor()
    @StateObject private var pairing = PairingStore()
    @State private var step: Step = .start
    @State private var logLines: [String] = []
    @State private var backupPath: String = ""
    @State private var restoring = false
    @State private var backingUp = false

    private var isTransferring: Bool { restoring || backingUp }

    private var prebuiltBackupPath: String {
        FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0]
            .appendingPathComponent("PrebuiltBackup").path
    }

    private enum Step: Equatable {
        case start
        case needVPN
        case needDeveloperMode
        case pairing
        case running
        case ready
        case failed(String)
    }

    var body: some View {
        ZStack {
            LiquidGlassBackground()

            ScrollView(showsIndicators: false) {
                VStack(alignment: .leading, spacing: 16) {
                    statusBanner
                    logView
                    actions
                }
                .padding(20)
            }
        }
        .onAppear {
            Task { await startFlow() }
        }
    }

    private var statusBanner: some View {
        HStack(spacing: 12) {
            Image(BuildInfo.brandLogoAsset)
                .resizable()
                .scaledToFill()
                .brandLogoChrome(size: 44, cornerRadius: 12)

            VStack(alignment: .leading, spacing: 2) {
                Text("LOOPBACK SESSION")
                    .font(.system(size: 10, weight: .bold))
                    .tracking(1.6)
                    .foregroundStyle(Theme.electricSky)
                Text("Turn VPN on first (LocalDevVPN or StosVPN).")
                    .font(.caption.weight(.semibold))
                    .foregroundStyle(Theme.iceWhite)
            }
            Spacer()
        }
        .padding(14)
        .liquidGlassCard(cornerRadius: 20, glow: Theme.electricSky)
    }

    private var logView: some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack(spacing: 6) {
                Circle()
                    .fill(step == .ready ? Theme.electricSky : Theme.neonMagenta)
                    .frame(width: 7, height: 7)
                    .shadow(color: (step == .ready ? Theme.electricSky : Theme.neonMagenta).opacity(0.9), radius: 4)
                Text("SESSION LOG")
                    .font(.system(size: 10, weight: .bold))
                    .tracking(1.6)
                    .foregroundStyle(Theme.iceLavender)
            }

            VStack(alignment: .leading, spacing: 5) {
                ForEach(Array(logLines.enumerated()), id: \.offset) { _, line in
                    Text(line)
                        .font(.system(.caption, design: .monospaced))
                        .foregroundStyle(Theme.iceWhite.opacity(0.92))
                        .frame(maxWidth: .infinity, alignment: .leading)
                }
                if logLines.isEmpty {
                    Text("Initializing…")
                        .font(.system(.caption, design: .monospaced))
                        .foregroundStyle(Theme.softLavenderLight.opacity(0.65))
                }
            }
            .padding(12)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(
                RoundedRectangle(cornerRadius: 14, style: .continuous)
                    .fill(Color.black.opacity(0.32))
                    .overlay(
                        RoundedRectangle(cornerRadius: 14, style: .continuous)
                            .stroke(Theme.iceLavender.opacity(0.18), lineWidth: 0.8)
                    )
            )
        }
        .padding(16)
        .frame(maxWidth: .infinity, alignment: .leading)
        .liquidGlassCard(cornerRadius: 22, glow: Theme.electricViolet)
    }

    @ViewBuilder
    private var actions: some View {
        switch step {
        case .start, .running:
            HStack(spacing: 12) {
                ProgressView()
                    .tint(Theme.electricSky)
                Text(step == .running ? "Starting minimuxer…" : "Checking tunnel…")
                    .font(.subheadline.weight(.semibold))
                    .foregroundStyle(Theme.iceWhite)
                Spacer()
            }
            .padding(16)
            .liquidGlassCard(cornerRadius: 20, glow: Theme.electricSky)
        case .needVPN:
            VStack(alignment: .leading, spacing: 12) {
                Text("Start LocalDevVPN or StosVPN, then tap Recheck.")
                    .font(.caption)
                    .foregroundStyle(Theme.iceLavender)
                Button("Recheck Tunnel") {
                    Task { await startFlow() }
                }
                .buttonStyle(.borderedProminent)
                .tint(Theme.electricViolet)
                .disabled(loop.isChecking)
            }
            .padding(16)
            .frame(maxWidth: .infinity, alignment: .leading)
            .liquidGlassCard(cornerRadius: 22, glow: Theme.neonMagenta)
        case .needDeveloperMode:
            VStack(alignment: .leading, spacing: 12) {
                Text("Turn on Developer Mode: Settings → Privacy & Security → Developer Mode. Reboot if asked. Tap Continue when on.")
                    .font(.caption)
                    .foregroundStyle(Theme.iceLavender)
                Button("Continue") {
                    appendLog("Checking Developer Mode… (confirm it is ON in Settings)")
                    step = .pairing
                    Task { await continueAfterDevMode() }
                }
                .buttonStyle(.borderedProminent)
                .tint(Theme.electricViolet)
                .disabled(loop.isChecking)
            }
            .padding(16)
            .frame(maxWidth: .infinity, alignment: .leading)
            .liquidGlassCard(cornerRadius: 22, glow: Theme.electricViolet)
        case .pairing:
            VStack(alignment: .leading, spacing: 10) {
                Text("Self-pairing with lockdownd over the VPN loopback. When prompted, approve in Settings → Privacy & Security → Developer Mode → Other Devices (enter your passcode). No file import needed.")
                    .font(.caption)
                    .foregroundStyle(Theme.iceLavender)
                Text("The app saves pairingfile.mobiledevicepairing in Documents automatically after approval.")
                    .font(.caption)
                    .foregroundStyle(Theme.softLavenderLight.opacity(0.9))
                Button("Retry Self-Pair") {
                    Task { await continueAfterDevMode() }
                }
                .buttonStyle(.borderedProminent)
                .tint(Theme.electricViolet)
            }
            .padding(16)
            .frame(maxWidth: .infinity, alignment: .leading)
            .liquidGlassCard(cornerRadius: 22, glow: Theme.neonMagenta)
        case .ready:
            VStack(alignment: .leading, spacing: 12) {
                Label("MOBILEBACKUP2", systemImage: "externaldrive.badge.checkmark")
                    .font(.system(size: 11, weight: .bold))
                    .tracking(1.5)
                    .foregroundStyle(Theme.electricSky)

                Text("Backup or restore (unencrypted) via MobileBackup2. Bundled PrebuiltBackup.zip auto-extracts on restore.")
                    .font(.caption)
                    .foregroundStyle(Theme.iceLavender)

                TextField("/var/mobile/Containers/Data/Application/.../Documents/PrebuiltBackup", text: $backupPath)
                    .textInputAutocapitalization(.never)
                    .autocorrectionDisabled()
                    .font(.system(.caption, design: .monospaced))
                    .padding(11)
                    .background(
                        RoundedRectangle(cornerRadius: 12, style: .continuous)
                            .fill(Color.black.opacity(0.35))
                            .overlay(
                                RoundedRectangle(cornerRadius: 12, style: .continuous)
                                    .stroke(Theme.iceLavender.opacity(0.25), lineWidth: 0.9)
                            )
                    )
                    .foregroundStyle(Theme.iceWhite)

                HStack(spacing: 10) {
                    Button(backingUp ? "Backing up…" : "Create Backup") {
                        Task { await createBackup() }
                    }
                    .buttonStyle(.borderedProminent)
                    .tint(Theme.electricSky)
                    .disabled(isTransferring || backupPath.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty)

                    Button(restoring ? "Restoring…" : "Restore Backup") {
                        Task { await restoreBackup() }
                    }
                    .buttonStyle(.borderedProminent)
                    .tint(Theme.electricViolet)
                    .disabled(isTransferring || backupPath.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty)

                    if isTransferring {
                        Button("Cancel", role: .destructive) {
                            appendLog("Cancelling MobileBackup2 operation…")
                            MinimuxerBridge.cancelMB2Restore()
                        }
                        .buttonStyle(.bordered)
                    }
                }

                Button("Use Prebuilt Backup") {
                    backupPath = prebuiltBackupPath
                    appendLog("Selected bundled PrebuiltBackup: \(prebuiltBackupPath)")
                }
                .buttonStyle(.bordered)
                .tint(Theme.iceLavender)

                if !MinimuxerBridge.hasRestoreBackup || !MinimuxerBridge.hasCreateBackup {
                    Text("Linked minimuxer is missing backup/restore symbols. Rebuild libminimuxer.a on macOS.")
                        .font(.caption2)
                        .foregroundStyle(.orange)
                }
            }
            .padding(16)
            .frame(maxWidth: .infinity, alignment: .leading)
            .liquidGlassCard(cornerRadius: 24, glow: Theme.electricViolet)
        case .failed(let msg):
            VStack(alignment: .leading, spacing: 12) {
                Text(msg)
                    .font(.caption.weight(.semibold))
                    .foregroundStyle(.orange)
                Button("Retry") {
                    Task { await startFlow() }
                }
                .buttonStyle(.borderedProminent)
                .tint(Theme.electricViolet)
            }
            .padding(16)
            .frame(maxWidth: .infinity, alignment: .leading)
            .liquidGlassCard(cornerRadius: 22, glow: Theme.neonMagenta)
        }
    }

    @MainActor
    private func appendLog(_ s: String) {
        logLines.append(s)
    }

    @MainActor
    private func startFlow() async {
        logLines = []
        step = .start
        await loop.refresh()
        pairing.refresh()
        appendLog("Turn VPN on first (LocalDevVPN/StosVPN).")

        guard loop.isTunnelUp || loop.lockdowndReachable else {
            appendLog("VPN/loopback not detected (10.7.0.1:62078 unreachable). Start VPN, then Recheck.")
            step = .needVPN
            return
        }
        if let vpn = loop.vpnInterface {
            appendLog("Loopback/VPN detected (\(vpn.name): \(vpn.address)).")
        } else {
            appendLog("Loopback lockdownd reachable (10.7.0.1:62078).")
        }
        // Developer Mode: no reliable public API; ask user to confirm.
        step = .needDeveloperMode
        appendLog("Enable Developer Mode in Settings if not enabled, then Continue.")
    }

    @MainActor
    private func continueAfterDevMode() async {
        await loop.refresh()
        pairing.refresh()
        if !loop.lockdowndReachable && !loop.isTunnelUp {
            appendLog("VPN/loopback lost. Turn VPN on and Retry.")
            step = .failed("VPN/loopback not available.")
            return
        }
        appendLog("With Developer Mode enabled, starting minimuxer (self-pair if needed)…")
        await runMinimuxer(autoRestorePrebuilt: true)
    }

    @MainActor
    private func runMinimuxer(autoRestorePrebuilt: Bool = false) async {
        pairing.refresh()
        guard MinimuxerBridge.isLinked else {
            appendLog("minimuxer core not linked. Rebuild aarch64 libminimuxer.a from minimuxer-master.")
            step = .failed("minimuxer core not linked.")
            return
        }
        step = pairing.hasPairingFile ? .running : .pairing
        appendLog("Starting minimuxer core…")
        let pairingPath = pairing.pairingURL.path
        let logDir = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0].path
        let (result, err) = await RestoreSessionPipeline.startMinimuxerCore(
            pairingPath: pairingPath,
            logDir: logDir
        )
        pairing.refresh()
        if pairing.hasPairingFile {
            appendLog("Pairing record saved (\(pairing.fileSize) bytes).")
        }

        if result == 0 {
            appendLog("minimuxer READY.")
            if let wirelessNote = err, !wirelessNote.isEmpty {
                appendLog(wirelessNote)
            }
            await RestoreSessionPipeline.logWirelessLockdownStatus(appendLog: appendLog)
            if backupPath.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
                backupPath = prebuiltBackupPath
                appendLog("Prebuilt backup ready at: \(prebuiltBackupPath)")
            }
            step = .ready
            if autoRestorePrebuilt {
                appendLog("Starting prebuilt backup restore…")
                await restoreBackup()
            }
        } else if result == MinimuxerBridge.autoPairPending {
            appendLog("Pairing approval still pending on device.")
            step = .pairing
        } else if result == -10 {
            appendLog("Linked lib missing minimuxer_start_with_paths. Rebuild Rust lib.")
            step = .failed("Old minimuxer API (rebuild lib).")
        } else {
            let errText = err ?? "no details"
            appendLog("minimuxer start failed (\(result)): \(errText)")
            step = .failed("minimuxer start failed (\(result)).")
        }
    }

    @MainActor
    private func createBackup() async {
        let path = backupPath.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !path.isEmpty else { return }
        guard MinimuxerBridge.hasCreateBackup else {
            appendLog("minimuxer_create_backup not linked. Rebuild libminimuxer.a.")
            return
        }
        backingUp = true
        appendLog("Creating backup into: \(path)")
        let (code, err) = await Task.detached(priority: .userInitiated) {
            let result = MinimuxerBridge.createBackup(path: path)
            let lastErr = result == 0 ? nil : MinimuxerBridge.lastError
            return (result, lastErr)
        }.value
        backingUp = false
        if code == 0 {
            appendLog("Backup created successfully (code 0).")
        } else {
            let errText = err ?? "no details"
            appendLog("Backup failed (code \(code)): \(errText)")
        }
    }

    @MainActor
    private func restoreBackup() async {
        let path = backupPath.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !path.isEmpty else { return }
        guard MinimuxerBridge.hasRestoreBackup else {
            appendLog("minimuxer_restore_backup not linked.")
            return
        }

        restoring = true

        // Auto-extract bundled PrebuiltBackup.zip if target backup isn't extracted yet
        let manifestPath = (path as NSString).appendingPathComponent("Manifest.db")
        if !FileManager.default.fileExists(atPath: manifestPath) {
            if let bundledZip = Bundle.main.url(forResource: "PrebuiltBackup", withExtension: "zip") {
                guard MinimuxerBridge.hasExtractZip else {
                    appendLog("minimuxer_extract_zip not linked. Rebuild libminimuxer.a.")
                    restoring = false
                    return
                }
                appendLog("Extracting bundled PrebuiltBackup.zip to \(path)…")
                let zipPath = bundledZip.path
                let (extractCode, extractErr) = await Task.detached(priority: .userInitiated) {
                    let rc = MinimuxerBridge.extractZip(zipPath: zipPath, destDir: path)
                    let lastErr = rc == 0 ? nil : MinimuxerBridge.lastError
                    return (rc, lastErr)
                }.value
                if extractCode != 0 {
                    appendLog("Failed to extract PrebuiltBackup.zip (code \(extractCode)): \(extractErr ?? "no details")")
                    restoring = false
                    return
                }
                appendLog("PrebuiltBackup.zip extracted.")
            } else {
                appendLog("Backup folder missing Manifest.db and no bundled PrebuiltBackup.zip found: \(path)")
                restoring = false
                return
            }
        }

        appendLog("Restoring backup from: \(path)")
        let (code, err) = await Task.detached(priority: .userInitiated) {
            let result = MinimuxerBridge.restoreBackup(path: path)
            let lastErr = result == 0 ? nil : MinimuxerBridge.lastError
            return (result, lastErr)
        }.value
        restoring = false
        if code == 0 {
            appendLog("Backup restore completed (code 0).")
        } else {
            let errText = err ?? "no details"
            appendLog("Backup restore failed (code \(code)): \(errText)")
        }
    }

}
