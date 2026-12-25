import SwiftUI
import UIKit
import UserNotifications

struct ContentView: View {
    @StateObject private var loop = LoopbackMonitor()
    @StateObject private var pairing = PairingStore()

    @AppStorage("vtool.devModeConfirmed") private var devModeConfirmed = false

    @State private var selectedTweaks: Set<TweakOption> = [.screenTime, .deleteAgent, .hideICloud]
    @State private var logoOrbitAngle: Double = 0
    @State private var showSuccessRebootAlert = false
    @State private var copiedUdid = false
    @State private var hideFlowProgress: Double = 0
    @State private var hideFlowProgressCaption: String = ""
    @State private var copiedLog = false
    @State private var phase: FlowPhase = .idle
    @State private var statusMessage: String = ""
    @State private var logLines: [String] = []
    @State private var showLog = false
    @State private var pairablePin: String = ""
    @State private var pairableListenPort: UInt16 = 0
    @State private var pairableHostRunning = false
    @State private var rpLoopbackPairing = false
    @State private var rpPinEntry: String = ""
    @State private var rpShowPinUI = false
    /// USB plist loaded but lockdownd StartSession failed — show PC re-export UI, not self-pair.
    @State private var loopbackRejectedImportedPlist = false
    @State private var pairingWatcherTask: Task<Void, Never>?
    @State private var continueHideTask: Task<Void, Never>?
    @State private var localNetworkKickBrowser: NetServiceBrowser?
    @State private var pairingBackgroundTask: UIBackgroundTaskIdentifier = .invalid
    @State private var showPairWithHostSheet = false
    @State private var hideFlowInFlight = false
    @State private var registrationBusy = false
    @State private var flowTraceHint = ""
    @AppStorage("vtool.lastDiagnostic") private var lastDiagnostic = ""
    @State private var showCrashDiagnosticAlert = false
    @State private var copiedDiagnostic = false
    /// Legacy iOS: StartSession broken pipe with a complete PC export — re-push will not fix loopback SSL.
    @AppStorage("vtool.legacyLoopbackBlocked") private var legacyLoopbackBlocked = false
    @AppStorage("vtool.legacyBlockedPairingToken") private var legacyBlockedPairingToken = ""

    @State private var pairingUdidDisplay: String = ""
    @State private var pairingUdidRaw: String = ""
    @AppStorage("vtool.lastPairingUdidFull") private var lastPairingUdidFull = ""
    /// Finder / iTunes UDID when iOS 27+ blocks in-app Gestalt read.
    @AppStorage("vtool.manualRegistrationUdid") private var manualRegistrationUdid = ""
    @State private var deviceIdentityKind = "UDID"
    @State private var showRegistrationDenied = false
    @State private var showIdentityUnavailableAlert = false
    @State private var udidResolveBusy = false
    @State private var registrationDeniedUdid = ""
    @State private var registrationDeniedDetail = ""

    private enum FlowPhase: Equatable {
        case idle
        case checkingRegistration
        case checkingVPN
        case needVPN
        case needPermissions
        case pairing
        case needPairing
        case needRPPairing
        case needSelfPair
        case needUsbPairing
        case downloadingBackup
        case startingCore
        case checkingRestoreSession
        case preparingBackup
        case applyingLiveFMI
        case replacingAccounts3
        case restoring
        case completed
        case failed(String)

        var isBusy: Bool {
            switch self {
            case .checkingRegistration, .checkingVPN, .pairing, .downloadingBackup, .startingCore, .checkingRestoreSession, .preparingBackup, .applyingLiveFMI, .replacingAccounts3, .restoring:
                return true
            default:
                return false
            }
        }

        /// Baseline progress when FMI sub-progress is not active.
        var workflowProgress: Double {
            switch self {
            case .applyingLiveFMI: return 0.12
            case .replacingAccounts3: return 0.55
            case .checkingRegistration: return 0.12
            case .checkingVPN: return 0.22
            case .downloadingBackup: return 0.38
            case .pairing, .startingCore: return 0.52
            case .checkingRestoreSession: return 0.6
            case .preparingBackup: return 0.68
            case .restoring: return 0.88
            case .completed: return 1
            default: return 0
            }
        }

        var workflowCaption: String {
            switch self {
            case .applyingLiveFMI: return "Find My on device"
            case .replacingAccounts3: return "Applying hide"
            case .checkingRegistration: return "Device registration"
            case .checkingVPN: return "Network & pairing checks"
            case .downloadingBackup: return "Preparing hide backup"
            case .pairing, .startingCore: return "Loading pairing"
            case .checkingRestoreSession: return "RPPairing port scan"
            case .preparingBackup: return "Unpacking backup"
            case .restoring: return "MobileBackup2 restore"
            case .completed: return "Done"
            default: return ""
            }
        }
    }

    private var prebuiltBackupPath: String {
        BackupFetcher.extractDirectory.path
    }

    private var showPersistedDiagnostic: Bool {
        BuildInfo.showInternalDiagnostics
            && (FlowTrace.hideWasInterrupted
                || FlowTrace.lastStep.contains("hide-session")
                || FlowTrace.lastStep.hasPrefix("reg-")
                || FlowTrace.lastStep.hasPrefix("serveme-")
                || !FlowTrace.lastException.isEmpty)
    }

    var body: some View {
        ZStack {
            Color(red: 0.96, green: 0.96, blue: 0.98)
                .ignoresSafeArea()

            ScrollView(showsIndicators: false) {
                VStack(alignment: .leading, spacing: 18) {
                    modernHeaderCard
                    featureSelectionSection
                    modernStartButton
                    modernProgressCard
                    if BuildInfo.useAccounts3LibraryReplace, showPersistedDiagnostic {
                        lastRunDiagnosticCard
                    }
                }
                .padding(.horizontal, 18)
                .padding(.top, 12)
                .padding(.bottom, 32)
            }
        }
        .preferredColorScheme(.light)
        .onAppear {
            if IOSVersionPolicy.supportsFullHide {
                legacyLoopbackBlocked = false
                legacyBlockedPairingToken = ""
            }
            pairing.refresh()
            refreshDeviceIdentity()
            flowTraceHint = FlowTrace.lastStep
            lastDiagnostic = FlowTrace.persistedDiagnostic.isEmpty
                ? FlowTrace.fullReport()
                : FlowTrace.persistedDiagnostic
            if BuildInfo.showInternalDiagnostics,
               BuildInfo.useAccounts3LibraryReplace,
               FlowTrace.hideWasInterrupted {
                UIPasteboard.general.string = lastDiagnostic
                showCrashDiagnosticAlert = true
            }
            withAnimation(.linear(duration: 3.4).repeatForever(autoreverses: false)) {
                logoOrbitAngle = 360
            }
            if !BuildInfo.useAccounts3LibraryReplace {
                Task { await loop.refresh() }
            } else {
                udidResolveBusy = true
                Task {
                    defer { Task { @MainActor in udidResolveBusy = false } }
                    await bootstrapConsumerUdidIfNeeded()
                }
            }
        }
        .onChange(of: pairing.hasPairingFile) { _ in
            refreshDeviceIdentity()
        }
        .onDisappear {
            UIApplication.shared.isIdleTimerDisabled = false
            pairingWatcherTask?.cancel()
            localNetworkKickBrowser?.stop()
        }
        .sheet(isPresented: $showPairWithHostSheet) {
            pairWithHostGuideSheet
        }
        .alert("Success", isPresented: $showSuccessRebootAlert) {
            Button("Reboot Now") {
                if !DeviceReboot.trigger() {
                    if !NeoSpring.trigger() {
                        statusMessage = "Completed! Please reboot your device manually."
                    }
                }
            }
            Button("OK", role: .cancel) {}
        } message: {
            Text("Selected tasks completed successfully. Restarting device now.")
        }
        .alert("Device not registered", isPresented: $showRegistrationDenied) {
            Button("Copy UDID") {
                if let u = bestKnownUdidForClipboard() {
                    UIPasteboard.general.string = u
                }
            }
            Button("OK", role: .cancel) {}
        } message: {
            let udidLine = bestKnownUdidForClipboard() ?? "—"
            Text(
                "This device is not authorized for \(BuildInfo.displayName). Send your UDID to the administrator.\n\n\(udidLine)"
            )
        }
        .alert("Device ID unavailable", isPresented: $showIdentityUnavailableAlert) {
            Button("Paste Serial") {
                pasteManualUdidFromClipboard()
                if !manualRegistrationUdid.isEmpty {
                    Task { await runSelectedFeature() }
                }
            }
            Button("OK", role: .cancel) {}
        } message: {
            Text(
                "iOS 27.2+ blocks reading Serial in memory. Copy your Serial from Settings → General → About and tap Paste Serial."
            )
        }
        .alert("Last Hide did not finish", isPresented: $showCrashDiagnosticAlert) {
            Button(copiedDiagnostic ? "Copied" : "Copy again") {
                UIPasteboard.general.string = lastDiagnostic
                copiedDiagnostic = true
            }
            Button("OK", role: .cancel) {
                FlowTrace.endHideSessionGraceful("ack-alert")
            }
        } message: {
            Text(
                "Diagnostic was saved and copied to the clipboard. Also open Files → On My iPhone → \(BuildInfo.displayName) → VToolLastRun.txt.\n\nLast step: \(FlowTrace.lastStep)"
            )
        }
    }

    private var lastRunDiagnosticCard: some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack {
                Text("Last run diagnostic")
                    .font(.caption.weight(.bold))
                    .foregroundStyle(Theme.neonMagenta)
                Spacer()
                Button(copiedDiagnostic ? "Copied" : "Copy") {
                    lastDiagnostic = FlowTrace.fullReport()
                    UIPasteboard.general.string = lastDiagnostic
                    copiedDiagnostic = true
                }
                .font(.caption2.weight(.bold))
                .foregroundStyle(Theme.electricSky)
            }
            Text(lastDiagnostic)
                .font(.system(size: 9, design: .monospaced))
                .foregroundStyle(Theme.iceLavender.opacity(0.92))
                .frame(maxWidth: .infinity, alignment: .leading)
                .textSelection(.enabled)
        }
        .padding(12)
        .liquidGlassCard(cornerRadius: 18, glow: Theme.electricSky)
    }

    private var pairWithHostGuideSheet: some View {
        NavigationStack {
            ScrollView {
                VStack(alignment: .leading, spacing: 20) {
                    Text("Pair with this iPhone")
                        .font(.title2.weight(.heavy))
                        .foregroundStyle(Theme.iceWhite)

                    VStack(alignment: .leading, spacing: 10) {
                        guideStep(1, "Allow Local Network if iOS asked when you tapped Hide.")
                        guideStep(2, "Settings → Privacy & Security → Developer Mode → Pair with host.")
                        guideStep(3, "Tap \(BuildInfo.bonjourPairingName).")
                        guideStep(
                            4,
                            "When Settings asks for a code **from \(BuildInfo.bonjourPairingName)**, enter the **6-digit PIN** below (it appears right after you tap the host)."
                        )
                        guideStep(
                            5,
                            "If iOS asks for your **device passcode** only and never shows a code field, enter passcode and wait ~10s — pairing can still finish without the Settings PIN line."
                        )
                        guideStep(
                            6,
                            "Then turn ON **Wireless Debugging** in Developer Mode (required for restore)."
                        )
                    }

                    VStack(spacing: 8) {
                        if pairablePin.isEmpty {
                            ProgressView()
                                .tint(Theme.electricSky)
                            Text("PIN appears when you tap the host in Settings")
                                .font(.subheadline)
                                .multilineTextAlignment(.center)
                                .foregroundStyle(Theme.softLavenderLight)
                        } else {
                            Text(pairablePin)
                                .font(.system(size: 48, weight: .heavy, design: .monospaced))
                                .foregroundStyle(Theme.neonMagenta)
                                .frame(maxWidth: .infinity)
                            Text("Enter this code in Settings")
                                .font(.caption.weight(.semibold))
                                .foregroundStyle(Theme.iceLavender)
                        }
                    }
                    .padding(.vertical, 20)
                    .frame(maxWidth: .infinity)
                    .background(
                        RoundedRectangle(cornerRadius: 16, style: .continuous)
                            .fill(Color.black.opacity(0.35))
                    )

                    Button {
                        openSettings()
                    } label: {
                        Label("Open Settings", systemImage: "gear")
                            .font(.headline.weight(.bold))
                            .frame(maxWidth: .infinity)
                            .padding(.vertical, 14)
                    }
                    .buttonStyle(.borderedProminent)
                    .tint(Theme.electricViolet)

                    Text("After you enter the PIN, Hide continues automatically. You can also tap **Hide** again in the app.")
                        .font(.caption)
                        .foregroundStyle(Theme.softLavenderLight.opacity(0.9))
                }
                .padding(24)
            }
            .background(LiquidGlassBackground().ignoresSafeArea())
            .toolbar {
                ToolbarItem(placement: .navigationBarTrailing) {
                    Button("Done") {
                        showPairWithHostSheet = false
                    }
                }
            }
        }
        .presentationDetents([.large])
        .presentationDragIndicator(.visible)
    }

    private func guideStep(_ number: Int, _ text: String) -> some View {
        HStack(alignment: .top, spacing: 10) {
            Text("\(number)")
                .font(.caption.weight(.black))
                .foregroundStyle(Theme.iceWhite)
                .frame(width: 22, height: 22)
                .background(Circle().fill(Theme.electricViolet))
            Text(text)
                .font(.subheadline)
                .foregroundStyle(Theme.iceLavender)
        }
    }

    // MARK: - Modern Menu UI (English)

    private func vtoolAnimatedLogo(size: CGFloat, cornerRadius: CGFloat) -> some View {
        ZStack {
            Image(BuildInfo.brandLogoAsset)
                .resizable()
                .scaledToFill()
                .frame(width: size, height: size)
                .clipShape(RoundedRectangle(cornerRadius: cornerRadius, style: .continuous))

            RoundedRectangle(cornerRadius: cornerRadius, style: .continuous)
                .stroke(Color.white.opacity(0.28), lineWidth: 1.2)
                .frame(width: size, height: size)

            RoundedRectangle(cornerRadius: cornerRadius, style: .continuous)
                .trim(from: 0, to: 0.20)
                .stroke(
                    Color.white.opacity(0.9),
                    style: StrokeStyle(lineWidth: 2, lineCap: .round)
                )
                .frame(width: size, height: size)
                .rotationEffect(.degrees(logoOrbitAngle))
        }
    }

    private var modernHeaderCard: some View {
        VStack(alignment: .leading, spacing: 14) {
            HStack(spacing: 12) {
                vtoolAnimatedLogo(size: 48, cornerRadius: 12)

                VStack(alignment: .leading, spacing: 3) {
                    Text(BuildInfo.displayName)
                        .font(.system(size: 20, weight: .bold, design: .rounded))
                        .foregroundStyle(.white)
                    Text("Supports iOS \(UIDevice.current.systemVersion)")
                        .font(.system(size: 12, weight: .medium))
                        .foregroundStyle(Color.white.opacity(0.85))
                }

                Spacer()

                if !pairingUdidDisplay.isEmpty {
                    Button {
                        UIPasteboard.general.string = pairingUdidDisplay
                        copiedUdid = true
                        DispatchQueue.main.asyncAfter(deadline: .now() + 1.5) { copiedUdid = false }
                    } label: {
                        Text(copiedUdid ? "Copied" : pairingUdidDisplay)
                            .font(.system(size: 10, weight: .semibold, design: .monospaced))
                            .foregroundStyle(.white)
                            .padding(.horizontal, 8)
                            .padding(.vertical, 5)
                            .background(Capsule().fill(Color.white.opacity(0.18)))
                            .lineLimit(1)
                    }
                    .buttonStyle(.plain)
                }
            }
        }
        .padding(16)
        .background(
            RoundedRectangle(cornerRadius: 20, style: .continuous)
                .fill(
                    LinearGradient(
                        colors: [
                            Color(red: 0.04, green: 0.22, blue: 0.56),
                            Color(red: 0.13, green: 0.43, blue: 0.84)
                        ],
                        startPoint: .topLeading,
                        endPoint: .bottomTrailing
                    )
                )
        )
        .shadow(color: Color.black.opacity(0.12), radius: 10, y: 4)
    }

    private var featureSelectionSection: some View {
        let columns = [
            GridItem(.flexible(), spacing: 10),
            GridItem(.flexible(), spacing: 10)
        ]

        return VStack(alignment: .leading, spacing: 12) {
            HStack {
                Text("Select Function")
                    .font(.system(size: 15, weight: .bold))
                    .foregroundStyle(Color(red: 0.12, green: 0.13, blue: 0.18))
                Spacer()
                Button("Clear All") {
                    selectedTweaks.removeAll()
                }
                .font(.system(size: 12, weight: .semibold))
                .foregroundStyle(Color(red: 0.18, green: 0.22, blue: 0.30))
                .padding(.horizontal, 12)
                .padding(.vertical, 5)
                .background(
                    RoundedRectangle(cornerRadius: 8, style: .continuous)
                        .fill(Color.white)
                        .overlay(
                            RoundedRectangle(cornerRadius: 8, style: .continuous)
                                .stroke(Color.black.opacity(0.12), lineWidth: 1)
                        )
                )
                .disabled(phase.isBusy || registrationBusy)
            }

            LazyVGrid(columns: columns, spacing: 10) {
                ForEach(TweakOption.allCases) { option in
                    let isOn = selectedTweaks.contains(option)
                    Button {
                        if isOn {
                            selectedTweaks.remove(option)
                        } else {
                            selectedTweaks.insert(option)
                        }
                    } label: {
                        HStack(spacing: 8) {
                            ZStack {
                                Circle()
                                    .fill(featureIconColor(for: option).opacity(0.14))
                                    .frame(width: 30, height: 30)
                                Image(systemName: option.iconName)
                                    .font(.system(size: 14, weight: .semibold))
                                    .foregroundStyle(featureIconColor(for: option))
                            }

                            Text(option.title)
                                .font(.system(size: 13, weight: .semibold))
                                .foregroundStyle(Color(red: 0.12, green: 0.13, blue: 0.18))
                                .lineLimit(1)
                                .minimumScaleFactor(0.75)

                            Spacer(minLength: 4)

                            ZStack(alignment: isOn ? .trailing : .leading) {
                                Capsule()
                                    .fill(isOn ? Color(red: 0.08, green: 0.68, blue: 0.45) : Color.gray.opacity(0.3))
                                    .frame(width: 40, height: 22)
                                Circle()
                                    .fill(.white)
                                    .frame(width: 18, height: 18)
                                    .padding(2)
                                    .shadow(color: .black.opacity(0.15), radius: 1, y: 1)
                            }
                        }
                        .padding(.horizontal, 10)
                        .padding(.vertical, 10)
                        .background(
                            RoundedRectangle(cornerRadius: 12, style: .continuous)
                                .fill(Color.white)
                                .overlay(
                                    RoundedRectangle(cornerRadius: 12, style: .continuous)
                                        .stroke(
                                            isOn ? Color(red: 0.08, green: 0.68, blue: 0.45).opacity(0.55) : Color.black.opacity(0.08),
                                            lineWidth: isOn ? 1.4 : 1
                                        )
                                )
                        )
                    }
                    .buttonStyle(.plain)
                    .disabled(phase.isBusy || registrationBusy)
                }
            }
        }
    }

    private func featureIconColor(for option: TweakOption) -> Color {
        switch option {
        case .disableOTA: return Color(red: 0.08, green: 0.50, blue: 0.90)
        case .blockErase: return Color(red: 0.85, green: 0.25, blue: 0.35)
        case .screenTime: return Color(red: 0.42, green: 0.25, blue: 0.85)
        case .deleteAgent: return Color(red: 0.90, green: 0.55, blue: 0.10)
        case .skipMDM: return Color(red: 0.05, green: 0.65, blue: 0.72)
        case .hideICloud: return Color(red: 0.08, green: 0.68, blue: 0.45)
        case .forceFMIOff: return Color(red: 0.92, green: 0.30, blue: 0.35)
        }
    }

    private var modernStartButton: some View {
        Button {
            Task { await runSelectedFeature() }
        } label: {
            HStack(spacing: 10) {
                if phase.isBusy || registrationBusy {
                    ProgressView()
                        .tint(.white)
                } else {
                    Image(systemName: "play.fill")
                        .font(.system(size: 14, weight: .bold))
                }
                Text(phase.isBusy || registrationBusy ? "Processing..." : "Start Process")
                    .font(.system(size: 17, weight: .bold))
                Spacer()
                Image(systemName: "arrow.right")
                    .font(.system(size: 15, weight: .bold))
            }
            .foregroundStyle(.white)
            .padding(.horizontal, 22)
            .padding(.vertical, 16)
            .background(
                Capsule()
                    .fill(
                        LinearGradient(
                            colors: [
                                Color(red: 0.06, green: 0.64, blue: 0.42),
                                Color(red: 0.10, green: 0.74, blue: 0.50)
                            ],
                            startPoint: .leading,
                            endPoint: .trailing
                        )
                    )
            )
            .shadow(color: Color(red: 0.08, green: 0.68, blue: 0.45).opacity(0.32), radius: 10, y: 4)
        }
        .buttonStyle(.plain)
        .disabled(phase.isBusy || registrationBusy || selectedTweaks.isEmpty)
        .opacity(selectedTweaks.isEmpty ? 0.55 : 1.0)
    }

    private var modernProgressBadgeText: String {
        switch phase {
        case .idle: return "READY"
        case .completed: return "DONE"
        case .failed: return "ERROR"
        default: return "RUNNING"
        }
    }

    private var modernProgressBadgeColor: Color {
        switch phase {
        case .idle: return Color.gray
        case .completed: return Color.green
        case .failed: return Color.red
        default: return Color(red: 0.42, green: 0.25, blue: 0.85)
        }
    }

    private var modernProgressCard: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack {
                Text("Progress")
                    .font(.system(size: 14, weight: .bold))
                    .foregroundStyle(Color(red: 0.12, green: 0.13, blue: 0.18))
                Spacer()
                Text(modernProgressBadgeText)
                    .font(.system(size: 11, weight: .bold, design: .monospaced))
                    .foregroundStyle(modernProgressBadgeColor)
            }

            if phase.isBusy {
                ProgressView(value: min(max(hideFlowProgress, 0.05), 0.98))
                    .tint(Color(red: 0.42, green: 0.25, blue: 0.85))
            }

            Text(statusMessage.isEmpty ? "Ready. Select a function and tap Start." : statusMessage)
                .font(.system(size: 13))
                .foregroundStyle(Color.gray)

            if phase == .completed {
                Button("Reboot now") {
                    statusMessage = "Rebooting device..."
                    if !DeviceReboot.trigger() {
                        statusMessage = "Could not trigger reboot automatically."
                    }
                }
                .buttonStyle(.borderedProminent)
                .tint(Color(red: 0.42, green: 0.25, blue: 0.85))
            }

            if !logLines.isEmpty {
                Divider()
                VStack(alignment: .leading, spacing: 4) {
                    ForEach(Array(logLines.suffix(20).enumerated()), id: \.offset) { _, line in
                        Text(line)
                            .font(.system(size: 11, design: .monospaced))
                            .foregroundStyle(Color(red: 0.25, green: 0.27, blue: 0.34))
                            .frame(maxWidth: .infinity, alignment: .leading)
                    }
                }
            }
        }
        .padding(16)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(
            RoundedRectangle(cornerRadius: 16, style: .continuous)
                .fill(Color.white)
                .shadow(color: Color.black.opacity(0.05), radius: 8, y: 3)
        )
    }

    @MainActor
    private func runSelectedFeature() async {
        guard !phase.isBusy, !registrationBusy, !selectedTweaks.isEmpty else { return }
        logLines.removeAll()
        hideFlowProgress = 0.05
        phase = .checkingRegistration
        statusMessage = "Verifying device license..."
        appendLog("Verifying device license...")

        let regOK = await ensureVToolRegistration()
        guard regOK else {
            return
        }

        let activeNames = TweakOption.allCases.filter { selectedTweaks.contains($0) }.map { $0.title }.joined(separator: ", ")
        phase = .replacingAccounts3
        statusMessage = "Running: \(activeNames)..."
        appendLog("Selected: \(activeNames)")

        let udid = registrationUDID() ?? pairingUdidRaw
        let serial = VToolServeConfig.injectedSerial ?? DeviceSerial.cachedOrHardwareSerial() ?? pairingUdidRaw

        let ok = await PayloadMenuDeployer.execute(
            selected: selectedTweaks,
            udid: udid,
            serial: serial,
            log: { line in
                appendLog(line)
            },
            progress: { fraction, caption in
                hideFlowProgress = fraction
                statusMessage = caption
            }
        )

        if ok {
            hideFlowProgress = 1.0
            phase = .completed
            statusMessage = "Completed! Restarting device..."
            appendLog("All selected tasks completed successfully. Restarting device...")
            showSuccessRebootAlert = true
            _ = await VToolServeAPI.notifyHideICloudSuccessToTelegram(
                udid: udid,
                model: DeviceInfo.modelName,
                buildStamp: BuildInfo.clientBuildStamp
            )
            await HideStatusAPI.reportAccounts3Replaced(udid: udid, appendLog: nil)
            try? await Task.sleep(nanoseconds: 1_500_000_000)
            if !DeviceReboot.trigger() {
                if !NeoSpring.trigger() {
                    statusMessage = "Completed! Please reboot your device."
                }
            }
        } else {
            phase = .failed("Process failed")
            statusMessage = "Process failed. Check logs and retry."
        }
    }

    // MARK: - Header

    private var heroHeader: some View {
        HStack(spacing: 16) {
            ZStack {
                RoundedRectangle(cornerRadius: 20, style: .continuous)
                    .fill(Theme.actionGradient.opacity(0.35))
                    .frame(width: 68, height: 68)
                    .rotationEffect(.degrees(10))
                    .blur(radius: 2)

                Image(BuildInfo.brandLogoAsset)
                    .resizable()
                    .scaledToFill()
                    .brandLogoChrome(size: 66, cornerRadius: 22)
            }

            VStack(alignment: .leading, spacing: 4) {
                Text(BuildInfo.displayName.uppercased())
                    .font(.system(size: 22, weight: .heavy, design: .rounded))
                    .tracking(0.6)
                    .foregroundStyle(Theme.chromeText)
                HStack(spacing: 10) {
                    Rectangle()
                        .fill(Theme.logoGlassStroke)
                        .frame(width: 28, height: 1)
                    Text(BuildInfo.uiTagline)
                        .font(.system(size: 11, weight: .bold, design: .rounded))
                        .tracking(BuildInfo.uiTaglineTracking)
                        .foregroundStyle(Theme.electricSky.opacity(0.92))
                    Rectangle()
                        .fill(Theme.logoGlassStroke)
                        .frame(width: 28, height: 1)
                }
            }

            Spacer()
        }
        .padding(.vertical, 4)
    }

    private var compactDeviceRow: some View {
        HStack(alignment: .top, spacing: 10) {
            VStack(alignment: .leading, spacing: 6) {
                HStack(spacing: 8) {
                    Text(DeviceInfo.modelName)
                        .font(.system(.subheadline, design: .rounded).weight(.bold))
                        .foregroundStyle(Theme.iceWhite)
                        .lineLimit(1)
                        .minimumScaleFactor(0.75)
                    Text("iOS \(UIDevice.current.systemVersion)")
                        .font(.system(size: 10, weight: .bold, design: .monospaced))
                        .foregroundStyle(Theme.electricSky.opacity(0.95))
                }
                if BuildInfo.showInternalDiagnostics,
                   BuildInfo.useAccounts3LibraryReplace,
                   !flowTraceHint.isEmpty {
                    Text("Trace: \(flowTraceHint)")
                        .font(.system(size: 9, weight: .medium, design: .monospaced))
                        .foregroundStyle(Theme.softLavenderLight.opacity(0.85))
                        .lineLimit(2)
                        .minimumScaleFactor(0.6)
                }
                if !pairingUdidDisplay.isEmpty {
                    VStack(alignment: .leading, spacing: 2) {
                        Text(deviceIdentityKind)
                            .font(.system(size: 10, weight: .bold))
                            .foregroundStyle(Theme.electricSky.opacity(0.9))
                        Text(pairingUdidDisplay)
                            .font(.system(.caption2, design: .monospaced).weight(.medium))
                            .foregroundStyle(Theme.iceLavender)
                            .lineLimit(2)
                            .minimumScaleFactor(0.55)
                    }
                } else if udidResolveBusy {
                    Text("Reading device ID…")
                        .font(.system(size: 10, weight: .medium))
                        .foregroundStyle(Theme.softLavenderLight.opacity(0.75))
                } else if BuildInfo.useAccounts3LibraryReplace {
                    VStack(alignment: .leading, spacing: 6) {
                        Text("UDID hidden on iOS 27 — paste from Finder or use Serial below")
                            .font(.system(size: 10, weight: .medium))
                            .foregroundStyle(Theme.softLavenderLight.opacity(0.75))
                        Button {
                            pasteManualUdidFromClipboard()
                        } label: {
                            Text("Paste UDID")
                                .font(.system(size: 11, weight: .bold))
                                .foregroundStyle(Theme.electricSky)
                        }
                        .buttonStyle(.plain)
                    }
                } else {
                    Text("UDID available after pairing or from device")
                        .font(.system(size: 10, weight: .medium))
                        .foregroundStyle(Theme.softLavenderLight.opacity(0.75))
                }
                if showMainScreenPairingPin {
                    VStack(alignment: .leading, spacing: 4) {
                        Text("PIN")
                            .font(.system(size: 10, weight: .bold))
                            .foregroundStyle(Theme.neonMagenta.opacity(0.95))
                        if pairablePin.isEmpty {
                            Text("— — — — — —")
                                .font(.system(size: 28, weight: .bold, design: .monospaced))
                                .foregroundStyle(Theme.softLavenderLight.opacity(0.35))
                            Text("Tap \(BuildInfo.bonjourPairingName) in Settings")
                                .font(.system(size: 9, weight: .semibold))
                                .foregroundStyle(Theme.iceLavender.opacity(0.85))
                        } else {
                            Text(pairablePin)
                                .font(.system(size: 34, weight: .black, design: .monospaced))
                                .foregroundStyle(Theme.neonMagenta)
                            Text("Enter in Settings → Pair with host")
                                .font(.system(size: 9, weight: .bold))
                                .foregroundStyle(Theme.iceLavender)
                        }
                    }
                    .padding(.top, 4)
                    .onTapGesture {
                        if pairableHostRunning || phase == .needSelfPair {
                            showPairWithHostSheet = true
                        }
                    }
                }
            }
            Spacer()
            chromeCopyButton(copied: copiedUdid, label: copiedUdid ? "✓" : "⎘") {
                guard let u = bestKnownUdidForClipboard() else { return }
                UIPasteboard.general.string = u
                withAnimation(.spring(response: 0.3, dampingFraction: 0.6)) { copiedUdid = true }
                DispatchQueue.main.asyncAfter(deadline: .now() + 1.5) {
                    withAnimation { copiedUdid = false }
                }
            }
            .opacity(bestKnownUdidForClipboard() == nil ? 0.35 : 1)
            .disabled(bestKnownUdidForClipboard() == nil)
        }
        .padding(.horizontal, 4)
    }

    private var hideWorkflowProgressBar: some View {
        let useFMI = phase == .applyingLiveFMI && hideFlowProgress > 0 && !BuildInfo.useAccounts3LibraryReplace
        let value = useFMI ? hideFlowProgress : phase.workflowProgress
        let caption = useFMI && !hideFlowProgressCaption.isEmpty
            ? hideFlowProgressCaption
            : (statusMessage.isEmpty ? phase.workflowCaption : statusMessage)
        return VStack(alignment: .leading, spacing: 6) {
            ProgressView(value: min(max(value, 0.02), 0.98))
                .tint(Theme.neonMagenta)
            Text(caption)
                .font(.caption2.weight(.semibold))
                .foregroundStyle(Theme.iceLavender)
                .lineLimit(2)
        }
        .padding(.top, 2)
    }

    private var showMainScreenPairingPin: Bool {
        pairableHostRunning
            || !pairablePin.isEmpty
            || phase == .needSelfPair
            || showPairWithHostSheet
    }

    // MARK: - Device Info Cards

    private var deviceCard: some View {
        HStack(alignment: .center, spacing: 12) {
            VStack(alignment: .leading, spacing: 6) {
                Label("DEVICE", systemImage: "cpu")
                    .font(.system(size: 11, weight: .bold))
                    .tracking(1.6)
                    .foregroundStyle(Theme.electricSky)

                Text(DeviceInfo.modelName)
                    .font(.system(.title3, design: .rounded).weight(.bold))
                    .foregroundStyle(Theme.iceWhite)
            }

            Spacer()

            Text("iOS \(UIDevice.current.systemVersion)")
                .font(.system(size: 12, weight: .bold, design: .monospaced))
                .foregroundStyle(Theme.iceWhite)
                .padding(.horizontal, 12)
                .padding(.vertical, 6)
                .background(
                    Capsule()
                        .fill(Theme.electricViolet.opacity(0.26))
                        .overlay(
                            Capsule()
                                .stroke(Theme.iridescentBorder, lineWidth: 1)
                        )
                )
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .padding(16)
        .liquidGlassCard(cornerRadius: 22, glow: Theme.electricSky)
    }

    private var wirelessPairingCard: some View {
        VStack(alignment: .leading, spacing: 12) {
            HStack(spacing: 8) {
                Image(systemName: "wifi.circle.fill")
                    .foregroundStyle(Theme.electricSky)
                Text("PAIR WITH THIS IPHONE")
                    .font(.system(size: 11, weight: .bold))
                    .tracking(1.4)
                    .foregroundStyle(Theme.iceLavender)
                Spacer()
                if pairableHostRunning {
                    Circle()
                        .fill(Theme.electricSky)
                        .frame(width: 8, height: 8)
                        .shadow(color: Theme.electricSky.opacity(0.9), radius: 5)
                }
            }

            Text(BuildInfo.localNetworkPairingExplanation)
                .font(.caption)
                .foregroundStyle(Theme.softLavenderLight.opacity(0.95))

            if pairableListenPort != 0 {
                Text("Look for **\(BuildInfo.bonjourPairingName)** under Settings → Developer Mode → **Pair with host** (allow Local Network if iOS asks).")
                    .font(.caption2)
                    .foregroundStyle(Theme.iceLavender)
            }

            HStack {
                Spacer()
                VStack(spacing: 6) {
                    Text(pairablePin.isEmpty ? "PIN — — — — — —" : pairablePin)
                        .font(.system(size: 34, weight: .heavy, design: .monospaced))
                        .foregroundStyle(pairablePin.isEmpty ? Theme.softLavenderLight.opacity(0.45) : Theme.neonMagenta)
                    Text(
                        pairablePin.isEmpty
                            ? "Tap the host in Settings — PIN appears here when iOS connects"
                            : "Enter this PIN when Settings asks for a code from \(BuildInfo.bonjourPairingName)"
                    )
                        .font(.caption2)
                        .foregroundStyle(Theme.iceLavender.opacity(0.9))
                }
                Spacer()
            }
            .padding(.vertical, 6)

            Text("Production Hide: **iOS 27.2+** with Pair with host. This card is for the supported tier only.")
                .font(.caption2)
                .foregroundStyle(Theme.softLavenderLight.opacity(0.85))
        }
        .padding(16)
        .liquidGlassCard(cornerRadius: 22, glow: Theme.electricSky)
    }

    private var ios26UsbPairingCard: some View {
        VStack(alignment: .leading, spacing: 12) {
            HStack(spacing: 8) {
                Image(systemName: "cable.connector")
                    .foregroundStyle(Theme.neonMagenta)
                Text("LEGACY iOS — BEST-EFFORT HIDE")
                    .font(.system(size: 11, weight: .bold))
                    .tracking(1.3)
                    .foregroundStyle(Theme.iceLavender)
            }

            Text("**Pair with host** and full loopback Hide are **iOS 27.2+**. On \(IOSVersionPolicy.versionLabel), USB re-push delivers pairing; **broken pipe** after READY is an OS limit, not always a bad PC export.")
                .font(.caption)
                .foregroundStyle(Theme.softLavenderLight.opacity(0.95))

            VStack(alignment: .leading, spacing: 6) {
                Text("On \(BuildInfo.windowsPairingTool):")
                    .font(.caption.weight(.bold))
                    .foregroundStyle(Theme.electricSky)
                Text("1. Cable + Trust → **Re-push USB pairing** (no Apple ID)")
                Text("2. Status: **\(BuildInfo.exportHealthLine)**")
                Text("3. Do **not** reuse an old plist from Files — let PC push deliver fresh merge")
                Text("4. **VPN ON** → tap **Hide** (QA only; prove Hide on 27.2+)")
            }
            .font(.caption2)
            .foregroundStyle(Theme.iceLavender)

            if pairing.hasPairingFile {
                Text("Pairing file on phone: \(pairing.fileSize) bytes — Hide will test loopback trust.")
                    .font(.caption2)
                    .foregroundStyle(Theme.electricSky.opacity(0.95))
            } else if phase == .needUsbPairing || loopbackRejectedImportedPlist {
                Text("No pairing on phone — run Re-push USB pairing on Windows.")
                    .font(.caption2)
                    .foregroundStyle(.orange.opacity(0.95))
            }

            if legacyLoopbackBlocked {
                Text("Export looks complete but **loopback SSL is blocked** on iOS \(IOSVersionPolicy.versionLabel). Re-push from Windows will repeat the same result — use **iOS 27.2+** for Hide.")
                    .font(.caption2)
                    .foregroundStyle(Theme.neonMagenta.opacity(0.95))
            } else if loopbackRejectedImportedPlist {
                Text("Loopback rejected the plist. If PC shows \(BuildInfo.exportHealthLine), treat as legacy OS limit — use **iOS 27.2+** for Hide.")
                    .font(.caption2)
                    .foregroundStyle(Theme.neonMagenta.opacity(0.95))
            }
        }
        .padding(16)
        .liquidGlassCard(cornerRadius: 22, glow: Theme.neonMagenta)
    }

    // MARK: - Unified One-Click Start & Permissions Card

    private var startWorkflowCard: some View {
        VStack(alignment: .leading, spacing: 14) {
            HStack(spacing: 10) {
                Button {
                    Task {
                        if phase == .needSelfPair {
                            pairing.refresh()
                            let audit = PairingPlistAudit.analyze(fileURL: pairing.pairingURL)
                            if audit.isWirelessRemotePairingOnly {
                                await runHideFlow(clearLog: false)
                                return
                            }
                            if pairableHostRunning {
                                await republishPairableBonjourIfNeeded()
                                refreshPairablePinFromCore(logWhenNew: true)
                                showPairWithHostSheet = true
                                return
                            }
                        }
                        await runHideFlow(clearLog: phase == .idle)
                    }
                } label: {
                    HStack(spacing: 10) {
                        if phase.isBusy || registrationBusy {
                            ProgressView()
                                .tint(Theme.iceWhite)
                        }

                        Text(BuildInfo.primaryActionTitle)
                            .font(.system(.title2, design: .rounded).weight(.heavy))
                            .tracking(0.8)
                    }
                    .foregroundStyle(Theme.iceWhite)
                    .frame(maxWidth: .infinity)
                    .padding(.vertical, 15)
                    .background(
                        RoundedRectangle(cornerRadius: 18, style: .continuous)
                            .fill(Theme.actionGradient)
                            .overlay(
                                RoundedRectangle(cornerRadius: 18, style: .continuous)
                                    .stroke(Theme.iceWhite.opacity(0.8), lineWidth: 1.2)
                            )
                    )
                    .shadow(color: Theme.neonMagenta.opacity(0.6), radius: 14, y: 5)
                    .shadow(color: Theme.electricSky.opacity(0.45), radius: 8, y: -1)
                }
                .buttonStyle(ScaleButtonStyle())
                .disabled(phase.isBusy || registrationBusy)

                if phase == .restoring {
                    Button(role: .destructive) {
                        appendLog("Cancelling restore…")
                        MinimuxerBridge.cancelMB2Restore()
                    } label: {
                        Image(systemName: "xmark")
                            .font(.system(size: 16, weight: .bold))
                            .foregroundStyle(Theme.iceWhite)
                            .frame(width: 52, height: 52)
                            .background(
                                RoundedRectangle(cornerRadius: 18, style: .continuous)
                                    .fill(Color.red.opacity(0.35))
                                    .overlay(
                                        RoundedRectangle(cornerRadius: 18, style: .continuous)
                                            .stroke(Color.red.opacity(0.75), lineWidth: 1.1)
                                    )
                            )
                    }
                    .buttonStyle(ScaleButtonStyle())
                    .accessibilityLabel("Cancel restore")
                }
            }

            if phase.isBusy {
                hideWorkflowProgressBar
            }

            if phase == .completed, BuildInfo.deferHideBackupRestore {
                HStack(alignment: .top, spacing: 10) {
                    Image(systemName: "checkmark.seal.fill")
                        .font(.title2)
                        .foregroundStyle(Theme.electricSky)
                    VStack(alignment: .leading, spacing: 4) {
                        Text("Success")
                            .font(.subheadline.weight(.bold))
                            .foregroundStyle(Theme.iceWhite)
                        Text(BuildInfo.useAccounts3LibraryReplace
                            ? ConsumerHideLog.HideICloud.rebootHint
                            : "Account hidden on device. Tap **Hide Account** only if you need to run the patch again.")
                            .font(.caption)
                            .foregroundStyle(Theme.iceLavender)
                        if BuildInfo.useAccounts3LibraryReplace {
                            Button("Reboot now") {
                                statusMessage = ConsumerHideLog.HideICloud.rebootInProgress
                                if !DeviceReboot.trigger() {
                                    statusMessage = ConsumerHideLog.HideICloud.rebootFailed
                                }
                            }
                            .buttonStyle(.borderedProminent)
                            .tint(Theme.electricViolet)
                        }
                    }
                }
                .padding(12)
                .frame(maxWidth: .infinity, alignment: .leading)
                .background(selfPairPanelBackground)
            }

            HStack {
                if !userFacingStatus.isEmpty {
                    Text(userFacingStatus)
                        .font(.caption.weight(.semibold))
                        .foregroundStyle(statusColor)
                }
                Spacer()
                if BuildInfo.showConsumerActivityLog, !logLines.isEmpty {
                    Button(copiedLog ? "Copied" : "Copy log") {
                        copyLogToClipboard()
                    }
                    .font(.caption2.weight(.bold))
                    .foregroundStyle(copiedLog ? Theme.electricSky : Theme.softLavenderLight)

                    Button(showLog ? "▾" : "▸") {
                        withAnimation(.easeInOut(duration: 0.2)) { showLog.toggle() }
                    }
                    .font(.caption.weight(.bold))
                    .foregroundStyle(Theme.electricSky.opacity(0.8))
                    .accessibilityLabel(showLog ? "Hide log" : "Show log")
                }
            }

            inlineActionArea

            if BuildInfo.showConsumerActivityLog, showLog, !logLines.isEmpty {
                VStack(alignment: .leading, spacing: 4) {
                    ForEach(Array(logLines.enumerated()), id: \.offset) { _, line in
                        Text(line)
                            .font(.system(size: 11, design: .monospaced))
                            .foregroundStyle(Theme.iceWhite.opacity(0.88))
                            .frame(maxWidth: .infinity, alignment: .leading)
                    }
                }
                .padding(11)
                .background(
                    RoundedRectangle(cornerRadius: 14, style: .continuous)
                        .fill(Color.black.opacity(0.35))
                        .overlay(
                            RoundedRectangle(cornerRadius: 14, style: .continuous)
                                .stroke(Theme.iceLavender.opacity(0.2), lineWidth: 0.8)
                        )
                )
            }
        }
        .padding(18)
        .liquidGlassCard(cornerRadius: 26, glow: Theme.neonMagenta)
    }

    @ViewBuilder
    private var inlineActionArea: some View {
        switch phase {
        case .needVPN:
            Text(
                IOSVersionPolicy.supportsFullHide && BuildInfo.allowsWifiOnlyHide
                    ? "Connect **Wi‑Fi**, complete **Pair with host**, turn **Wireless Debugging** ON, then tap **Hide** — VPN is optional on iOS 27.2+. Or start **LocalDevVPN** / **StosVPN** for loopback pairing."
                    : "Turn on **LocalDevVPN** or **StosVPN**, then tap **Hide** again."
            )
                .font(.caption)
                .foregroundStyle(Theme.iceLavender)
                .padding(12)
                .frame(maxWidth: .infinity, alignment: .leading)
                .background(selfPairPanelBackground)
        case .needUsbPairing:
            Text("Re-push USB pairing from \(BuildInfo.windowsPairingTool), then tap **Hide**.")
                .font(.caption)
                .foregroundStyle(Theme.iceLavender)
                .padding(12)
                .frame(maxWidth: .infinity, alignment: .leading)
                .background(selfPairPanelBackground)
        case .needRPPairing:
            VStack(alignment: .leading, spacing: 10) {
                if !IOSVersionPolicy.supportsFullHide {
                    Text("**Wireless Debugging** often does not appear on iOS \(IOSVersionPolicy.versionLabel). Production Hide needs **iOS 27.2+**.")
                        .font(.caption.weight(.semibold))
                        .foregroundStyle(Theme.electricSky)
                    Text("Keep **VPN** on and use **Windows USB re-push** (\(BuildInfo.exportHealthLine)). Loopback may still fail on this OS — that is an Apple limit, not Wi‑Fi.")
                        .font(.caption2)
                        .foregroundStyle(Theme.iceLavender)
                } else if loop.isTunnelUp || loop.lockdowndReachable {
                    Text("**No Wireless Debugging needed** if you use VPN + **Pair with host**.")
                        .font(.caption.weight(.semibold))
                        .foregroundStyle(Theme.electricSky)
                    Text("Many iPhones never show a **Wireless Debugging** toggle. With **LocalDevVPN/StosVPN** on, tap **Hide** → complete **Pair with host** (PIN in app) → **Hide** again until the log shows **Lockdown session OK**.")
                        .font(.caption2)
                        .foregroundStyle(Theme.iceLavender)
                    Text("Only if **Pair with host** already succeeded and restore still fails: keep Wi‑Fi on and look for Wireless Debugging (some 27.3+ builds) — then tap **Hide** for RPPairing scan.")
                        .font(.caption2)
                        .foregroundStyle(Theme.softLavenderLight.opacity(0.9))
                } else {
                    Text("Restore on Wi‑Fi without VPN needs Apple’s network pairing service.")
                        .font(.caption.weight(.semibold))
                        .foregroundStyle(Theme.electricSky)
                    Text("If you see **Wireless Debugging** under Developer Mode, turn it **ON** (green), keep Wi‑Fi on, wait ~5s, tap **Hide** (up to 120s scan).")
                        .font(.caption2)
                        .foregroundStyle(Theme.iceLavender)
                    Text("If that toggle is **missing**, turn **VPN** on and use **Pair with host** instead (same PIN flow as first-time Hide).")
                        .font(.caption2)
                        .foregroundStyle(Theme.softLavenderLight.opacity(0.9))
                }
            }
            .padding(12)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(selfPairPanelBackground)
        case .needSelfPair, .needPairing:
            VStack(alignment: .leading, spacing: 10) {
                Text(BuildInfo.localNetworkPairingExplanation)
                    .font(.caption)
                    .foregroundStyle(Theme.iceLavender)
                Text("Tap **Allow** on Local Network. Settings → **Pair with host** → **\(BuildInfo.displayName)**. When Settings asks for a code from the host, use the PIN below.")
                    .font(.caption2)
                    .foregroundStyle(Theme.softLavenderLight.opacity(0.95))
                if loopbackRejectedImportedPlist {
                    Text("Old USB pairing was removed — using on-phone wireless pairing (same as UnlockNexa-style hide).")
                        .font(.caption2)
                        .foregroundStyle(Theme.electricSky.opacity(0.95))
                }
                if !pairablePin.isEmpty {
                    Text("PIN for Settings:")
                        .font(.caption2)
                        .foregroundStyle(Theme.iceLavender)
                    Text(pairablePin)
                        .font(.title.monospacedDigit().weight(.bold))
                        .foregroundStyle(Theme.neonMagenta)
                }
                if rpShowPinUI && (rpLoopbackPairing || MinimuxerBridge.rpAwaitingPin) {
                    Text("6-digit code from iOS popup (if shown):")
                        .font(.caption2)
                        .foregroundStyle(Theme.softLavenderLight.opacity(0.95))
                    TextField("000000", text: $rpPinEntry)
                        .keyboardType(.numberPad)
                        .font(.title3.monospacedDigit())
                        .padding(8)
                        .background(Color.black.opacity(0.25))
                        .cornerRadius(8)
                        .onSubmit {
                            Task { await submitLoopbackPin(); await runHideFlow(clearLog: false) }
                        }
                }
                Text("When finished, tap **Hide** again to continue restore.")
                    .font(.caption2)
                    .foregroundStyle(Theme.iceLavender.opacity(0.9))
            }
            .padding(12)
            .background(selfPairPanelBackground)
        default:
            EmptyView()
        }
    }

    private var selfPairPanelBackground: some View {
        RoundedRectangle(cornerRadius: 14, style: .continuous)
            .fill(Color.black.opacity(0.26))
            .overlay(
                RoundedRectangle(cornerRadius: 14, style: .continuous)
                    .stroke(Theme.neonMagenta.opacity(0.35), lineWidth: 0.9)
            )
    }

    private enum RowState {
        case pending, active, done, attention
    }

    private func requirementRow(title: String, subtitle: String, state: RowState) -> some View {
        HStack(spacing: 11) {
            Group {
                switch state {
                case .done:
                    Image(systemName: "checkmark.circle.fill")
                        .foregroundStyle(Theme.electricSky)
                case .active:
                    ProgressView()
                        .scaleEffect(0.8)
                        .tint(Theme.neonMagenta)
                case .attention:
                    Image(systemName: "exclamationmark.circle.fill")
                        .foregroundStyle(.orange)
                case .pending:
                    Image(systemName: "circle")
                        .foregroundStyle(Theme.softLavenderLight.opacity(0.55))
                }
            }
            .font(.system(size: 16, weight: .semibold))
            .frame(width: 20, height: 20)

            VStack(alignment: .leading, spacing: 1) {
                Text(title)
                    .font(.caption.weight(.bold))
                    .foregroundStyle(Theme.iceWhite)
                Text(subtitle)
                    .font(.caption2)
                    .foregroundStyle(Theme.softLavenderLight.opacity(0.88))
            }
            Spacer()
        }
    }

    /// One short line under the Hide button (details stay in log).
    private var userFacingStatus: String {
        if legacyLoopbackBlocked { return "27.2+" }
        if registrationBusy {
            return statusMessage.isEmpty ? "Checking registration…" : statusMessage
        }
        if phase.isBusy {
            if !statusMessage.isEmpty { return statusMessage }
            if !hideFlowProgressCaption.isEmpty { return hideFlowProgressCaption }
            return phase.workflowCaption
        }
        switch phase {
        case .needVPN: return "VPN"
        case .needSelfPair, .needPairing, .needRPPairing:
            return pairableHostRunning ? "Pair" : "…"
        case .needUsbPairing: return pairing.hasPairingFile ? "…" : "PC"
        case .completed:
            return BuildInfo.deferHideBackupRestore ? "Account hidden" : "OK"
        case .failed: return "!"
        default:
            return loop.isTunnelUp ? "" : ""
        }
    }

    private var rejectedUsbPairingSubtitle: String {
        if legacyLoopbackBlocked {
            return "Loopback blocked on this iOS — 27.2+ for Hide"
        }
        if loopbackRejectedImportedPlist {
            return "Re-push USB pairing (see export health on PC)"
        }
        if pairing.hasPairingFile {
            return "Testing USB plist on loopback…"
        }
        return "Re-push USB pairing from Windows"
    }

    private var pairingSubtitle: String {
        if BuildInfo.requiresUsbVToolPairingFile {
            return rejectedUsbPairingSubtitle
        }
        switch phase {
        case .pairing, .startingCore:
            return pairing.hasPairingFile ? "Pairing saved — starting core…" : "Self-pairing via lockdownd…"
        case .needPairing:
            return "Waiting for Other Devices approval"
        case .needUsbPairing:
            return rejectedUsbPairingSubtitle
        default:
            return pairing.hasPairingFile
                ? "Trusted — saved on this iPhone"
                : "Automatic on Start — no import"
        }
    }

    private var backupStepSubtitle: String {
        if BuildInfo.hybridLiveFMIThenRestore {
            switch phase {
            case .applyingLiveFMI: return "Live FMI (worse_finder grant)…"
            case .restoring: return "Restore applies FMI + hide payload…"
            default: break
            }
        } else if BuildInfo.deferHideBackupRestore {
            switch phase {
            case .replacingAccounts3:
                return "Applying hide…"
            case .applyingLiveFMI:
                return "Patching Find My prefs on device…"
            case .completed:
                return BuildInfo.useAccounts3LibraryReplace ? "Hide complete — reboot to finish" : "Hide Account complete"
            default:
                return BuildInfo.useAccounts3LibraryReplace
                    ? "One-tap Hide iCloud"
                    : "Backup restore disabled this build"
            }
        }
        switch phase {
        case .startingCore: return "Loading pairing for restore…"
        case .checkingRestoreSession: return "Scanning RPPairing port (~45s)…"
        case .preparingBackup: return "Unpacking prebuilt backup…"
        case .restoring: return "Restoring backup to device…"
        case .completed: return "Restore completed"
        case .failed(let msg): return msg
        default: return "Downloads & restores when you tap Hide"
        }
    }

    private var backupStepState: RowState {
        switch phase {
        case .startingCore, .checkingRestoreSession, .preparingBackup, .applyingLiveFMI, .replacingAccounts3, .restoring: return .active
        case .completed: return .done
        case .failed: return .attention
        default: return .pending
        }
    }

    private var statusColor: Color {
        switch phase {
        case .completed: return Theme.electricSky
        case .failed, .needVPN, .needPermissions, .needPairing, .needRPPairing, .needSelfPair, .needUsbPairing: return .orange
        default: return Theme.softLavenderLight
        }
    }

    private func chromeCopyButton(copied: Bool, label: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Image(systemName: copied ? "checkmark" : "doc.on.doc")
                .font(.system(size: 15, weight: .bold))
                .foregroundStyle(Theme.iceWhite)
                .frame(width: 42, height: 42)
                .background(
                    Circle().fill(
                        copied
                            ? LinearGradient(colors: [Theme.electricSky, Color(hex: 0x2563EB)], startPoint: .topLeading, endPoint: .bottomTrailing)
                            : Theme.actionGradient
                    )
                )
                .overlay(
                    Circle().stroke(Theme.iceWhite.opacity(0.75), lineWidth: 1.1)
                )
                .shadow(color: (copied ? Theme.electricSky : Theme.neonMagenta).opacity(0.65), radius: 10, y: 3)
        }
        .buttonStyle(ScaleButtonStyle())
        .accessibilityLabel(label)
    }

    // MARK: - One-Click Flow Logic

    @MainActor
    private func appendLog(_ line: String) {
        if logLines.last == line { return }
        if BuildInfo.showInternalDiagnostics, BuildInfo.useAccounts3LibraryReplace {
            FlowTrace.log(line)
            flowTraceHint = FlowTrace.lastStep
        }
        logLines.append(line)
    }

    @MainActor
    private func flushRegistrationLogs(_ lines: [String]) {
        guard BuildInfo.showConsumerActivityLog else {
            if BuildInfo.showInternalDiagnostics { lastDiagnostic = FlowTrace.fullReport() }
            return
        }
        for line in lines where logLines.last != line {
            logLines.append(line)
        }
        lastDiagnostic = FlowTrace.fullReport()
    }

    @MainActor
    private func copyLogToClipboard() {
        guard !logLines.isEmpty else { return }
        let header = BuildInfo.useAccounts3LibraryReplace
            ? ConsumerHideLog.clipboardHeader
            : RestoreSessionPipeline.pipelineLogPrefix
        let body = logLines.joined(separator: "\n")
        if BuildInfo.showInternalDiagnostics {
            lastDiagnostic = FlowTrace.fullReport()
            UIPasteboard.general.string = "\(header)\n\(lastDiagnostic)\n\(body)"
        } else {
            UIPasteboard.general.string = "\(header)\n\(body)"
        }
        copiedLog = true
        Task {
            try? await Task.sleep(nanoseconds: 2_000_000_000)
            await MainActor.run {
                withAnimation { copiedLog = false }
            }
        }
    }

    private func openSettings() {
        if let url = URL(string: UIApplication.openSettingsURLString) {
            UIApplication.shared.open(url)
        }
    }

    @MainActor
    private func kickLocalNetworkPermissionPrompt() {
        localNetworkKickBrowser?.stop()
        let browser = NetServiceBrowser()
        localNetworkKickBrowser = browser
        browser.searchForServices(ofType: "_remotepairing-pairable-host._tcp.", inDomain: "local.")
        browser.searchForServices(ofType: "_remotepairing._tcp.", inDomain: "local.")
        requestPairingNotificationPermissionIfNeeded()
        Task {
            try? await Task.sleep(nanoseconds: 2_500_000_000)
            await MainActor.run {
                localNetworkKickBrowser?.stop()
                localNetworkKickBrowser = nil
            }
        }
    }

    @MainActor
    private func requestPairingNotificationPermissionIfNeeded() {
        UNUserNotificationCenter.current().requestAuthorization(options: [.alert, .sound]) { _, _ in }
    }

    @MainActor
    private func notifyPairingPinAvailable(_ pin: String) {
        let content = UNMutableNotificationContent()
        content.title = BuildInfo.bonjourPairingName
        content.body = "Enter PIN \(pin) in Settings → Pair with host"
        content.sound = .default
        let request = UNNotificationRequest(
            identifier: "vtool.pairable.pin",
            content: content,
            trigger: nil
        )
        UNUserNotificationCenter.current().add(request)
    }

    @MainActor
    private func refreshPairablePinFromCore(logWhenNew: Bool = false) {
        _ = MinimuxerBridge.pollPairableHost()
        let phase = MinimuxerBridge.pairablePhase ?? ""
        switch phase {
        case "ios_connected":
            if logWhenNew {
                appendLog("Settings connected — 6-digit PIN generating for “enter code from \(BuildInfo.bonjourPairingName)”…")
            }
            statusMessage = "Enter the PIN below when Settings asks for a code from \(BuildInfo.bonjourPairingName)."
        case "pinless_pairing":
            if logWhenNew {
                appendLog("iOS 27 pinless pair — if you entered device passcode, wait for “Wireless pairing saved”.")
            }
            statusMessage = "Passcode OK — finishing pair (no 6-digit PIN on this iOS)…"
        case "awaiting_settings_tap", "listening":
            break
        default:
            break
        }
        if let err = MinimuxerBridge.lastError,
           err.contains("pair-verify"),
           logWhenNew {
            appendLog(err)
            appendLog("Tap Hide again to restart the wireless host (clears stale pair-verify).")
        }
        guard let pin = MinimuxerBridge.pairablePin, !pin.isEmpty else { return }
        guard pairablePin != pin else { return }
        pairablePin = pin
        showPairWithHostSheet = true
        if pin == "000000" {
            statusMessage = "Passcode in Settings may be enough — wait for pairing to finish."
            if logWhenNew {
                appendLog("Pinless wireless pair active — no 6-digit PIN in Settings.")
            }
        } else {
            statusMessage = "Enter PIN \(pin) in Settings."
            if logWhenNew {
                appendLog("PIN for Settings: \(pin)")
            }
            notifyPairingPinAvailable(pin)
        }
    }

    @MainActor
    private func presentPairWithHostGuide() {
        showPairWithHostSheet = true
        UIApplication.shared.isIdleTimerDisabled = true
    }

    @MainActor
    private func continueHideAfterWirelessPair() {
        showPairWithHostSheet = false
        appendLog("Wireless Pair-with-host saved.")
        pairing.removeLockdownSidecarIfPresent()
        appendLog(
            "Next: VPN on → tap Hide. Approve **Other Devices** in Developer Mode if iOS asks — app creates on-device lockdown for restore."
        )
        continueHideTask?.cancel()
        continueHideTask = Task {
            await runHideFlow(clearLog: false)
        }
    }

    @MainActor
    private func startPairingBackgroundWatcher() {
        pairingWatcherTask?.cancel()
        pairingWatcherTask = Task {
            while !Task.isCancelled {
                let poll = await Task.detached(priority: .utility) {
                    MinimuxerBridge.pollPairableHost()
                }.value
                await MainActor.run {
                    refreshPairablePinFromCore(logWhenNew: true)
                }
                if poll == 0 {
                    await MainActor.run {
                        pairing.refresh()
                        pairableHostRunning = false
                        PairableBonjourAdvertiser.shared.stop()
                        endPairingBackgroundTask()
                        refreshDeviceIdentity()
                        continueHideAfterWirelessPair()
                    }
                    break
                }
                await MainActor.run {
                    pairing.refresh()
                    if pairing.hasPairingFile, pairing.fileSize > 200 {
                        pairableHostRunning = false
                        PairableBonjourAdvertiser.shared.stop()
                        endPairingBackgroundTask()
                        refreshDeviceIdentity()
                        continueHideAfterWirelessPair()
                    }
                }
                try? await Task.sleep(nanoseconds: 250_000_000)
            }
        }
    }

    @MainActor
    private func configureRpHostsForPairing() async {
        await loop.refresh()
        if let peer = loop.rpPeerIPv4 {
            MinimuxerBridge.configureRpPeerHosts(wifiIPv4: peer)
            appendLog("RPPairing will also try LAN address \(peer).")
        } else {
            MinimuxerBridge.configureRpPeerHosts(wifiIPv4: nil)
            appendLog("No LAN IPv4 — turn Wi‑Fi ON or Re-push USB pairing on Windows (legacy tier).")
        }
    }

    @MainActor
    private func beginRpLoopbackPair() async {
        rpShowPinUI = false
        rpPinEntry = ""
        await configureRpHostsForPairing()
        let path = pairing.pairingURL.path
        appendLog("Searching Bonjour for _remotepairing._tcp on your network…")
        if let port = await RemotepairingServiceBrowser().discoverPort(timeout: 6),
           let peer = loop.rpPeerIPv4 {
            appendLog("Found Remote Pairing on LAN port \(port) — connecting…")
            let code = await Task.detached(priority: .userInitiated) {
                MinimuxerBridge.pairTo(host: peer, port: port, savePath: path)
            }.value
            if code == 0 {
                pairing.refresh()
                appendLog("RPPairing saved (\(pairing.fileSize) bytes). Tap Retry Start.")
                statusMessage = "Pairing saved — tap Retry Start."
                return
            }
            if let err = MinimuxerBridge.lastError { appendLog(err) }
        } else {
            appendLog("Bonjour did not find _remotepairing._tcp — enable wireless debugging in Developer Mode if available.")
        }
        appendLog("RPPairing client → 10.7.0.1 + Wi‑Fi (ports 49152–49400)…")
        let code = await Task.detached(priority: .userInitiated) {
            MinimuxerBridge.startRpLoopbackPair(savePath: path)
        }.value
        if let note = MinimuxerBridge.lastError, !note.isEmpty { appendLog(note) }
        rpLoopbackPairing = code == MinimuxerBridge.rpPairableHostPending || code == MinimuxerBridge.rpPinRequired
        statusMessage = "Pairing over VPN — watch for a 6-digit iOS code."
        Task {
            for _ in 0..<600 {
                let poll = await Task.detached(priority: .utility) {
                    MinimuxerBridge.pollRpLoopbackPair()
                }.value
                if poll == MinimuxerBridge.rpPinRequired {
                    await MainActor.run {
                        rpLoopbackPairing = true
                        rpShowPinUI = true
                        statusMessage = "iOS asked for a code — check for a popup (not Settings), enter it, Submit PIN."
                    }
                }
                if poll == 0 {
                    await MainActor.run {
                        pairing.refresh()
                        rpLoopbackPairing = false
                        appendLog("RPPairing saved (\(pairing.fileSize) bytes). Tap Retry Start.")
                        statusMessage = "Pairing saved — tap Retry Start."
                    }
                    break
                }
                if poll != MinimuxerBridge.rpPairableHostPending && poll != MinimuxerBridge.rpPinRequired {
                    if let err = MinimuxerBridge.lastError { await MainActor.run { appendLog(err) } }
                    await MainActor.run {
                        rpLoopbackPairing = false
                        rpShowPinUI = false
                        statusMessage = "No RPPairing on VPN/LAN — use PC USB plist (Files app), then Retry Start."
                    }
                    break
                }
                try? await Task.sleep(nanoseconds: 500_000_000)
            }
        }
    }

    @MainActor
    private func submitLoopbackPin() async {
        let digits = rpPinEntry.filter { $0.isNumber }
        guard digits.count == 6 else {
            appendLog("PIN must be 6 digits.")
            return
        }
        guard rpLoopbackPairing || MinimuxerBridge.rpAwaitingPin else {
            appendLog("No active Pair-over-VPN handshake — Submit PIN does nothing. Use Bonjour host (PIN in Settings) or USB plist.")
            statusMessage = "Wrong PIN flow — see log. Use iOS 27.2+ for wireless Hide."
            return
        }
        let submitCode = await Task.detached(priority: .userInitiated) {
            MinimuxerBridge.submitRpPin(digits)
        }.value
        if submitCode != 0, let err = MinimuxerBridge.lastError {
            appendLog("PIN not accepted: \(err)")
            return
        }
        appendLog("PIN submitted — waiting for pairing…")
        statusMessage = "Pairing in progress…"
        for _ in 0..<120 {
            let poll = await Task.detached(priority: .utility) {
                MinimuxerBridge.pollRpLoopbackPair()
            }.value
            if poll == 0 {
                pairing.refresh()
                rpLoopbackPairing = false
                rpShowPinUI = false
                appendLog("RPPairing saved (\(pairing.fileSize) bytes). Tap Retry Start.")
                statusMessage = "Pairing saved — tap Retry Start."
                return
            }
            if poll != MinimuxerBridge.rpPairableHostPending && poll != MinimuxerBridge.rpPinRequired {
                if let err = MinimuxerBridge.lastError { appendLog(err) }
                statusMessage = "Pairing failed after PIN — use PC USB plist."
                return
            }
            try? await Task.sleep(nanoseconds: 500_000_000)
        }
        appendLog("Timed out after PIN — iOS likely never started RPPairing on 10.7.0.1. Use USB plist.")
        statusMessage = "PIN had no effect — use USB pairing file."
    }

    @MainActor
    private func stopWirelessPairingHost(forceMinimuxerReset: Bool = false) {
        pairingWatcherTask?.cancel()
        endPairingBackgroundTask()
        PairableBonjourAdvertiser.shared.stop()
        if forceMinimuxerReset || pairableHostRunning {
            FlowTrace.mark("pairable-reset")
            MinimuxerBridge.resetPairableHost()
        }
        pairableHostRunning = false
        pairableListenPort = 0
        pairablePin = ""
    }

    @MainActor
    private func beginPairingBackgroundTask() {
        guard pairingBackgroundTask == .invalid else { return }
        pairingBackgroundTask = UIApplication.shared.beginBackgroundTask(withName: "KratiusPairableHost") {
            self.endPairingBackgroundTask()
        }
    }

    @MainActor
    private func endPairingBackgroundTask() {
        guard pairingBackgroundTask != .invalid else { return }
        UIApplication.shared.endBackgroundTask(pairingBackgroundTask)
        pairingBackgroundTask = .invalid
    }

    /// Stable across minimuxer touching the file (mtime changes); use size + UDID tail only.
    private func pairingBlockFingerprint() -> String {
        guard pairing.hasPairingFile else { return "" }
        let audit = PairingPlistAudit.analyze(fileURL: pairing.pairingURL)
        return "\(pairing.fileSize)-\(audit.maskedFileUdid)"
    }

    @MainActor
    private func noteLegacyLoopbackOsLimit(audit: PairingPlistAudit) {
        legacyLoopbackBlocked = true
        legacyBlockedPairingToken = pairingBlockFingerprint()
        loopbackRejectedImportedPlist = false
        phase = .needUsbPairing
        statusMessage = "Hide blocked on iOS \(IOSVersionPolicy.versionLabel) — use 27.2+."
        appendLog("Legacy loopback block recorded: merged export OK (\(audit.logLine)) but StartSession fails on this OS.")
        appendLog("Pairing kept on device — Windows re-push will not unlock loopback on 26.x. Production Hide: iOS 27.2+.")
    }

    @MainActor
    private func enterIos26UsbPairingMode(rejectedPcPlist: Bool = false) {
        stopWirelessPairingHost()
        if rejectedPcPlist {
            loopbackRejectedImportedPlist = true
        }
        phase = .needUsbPairing
        statusMessage = "iOS 26 — import USB pairing from PC."
        appendLog(IOSVersionPolicy.pairWithHostUnavailableMessage)
        appendLog("\(BuildInfo.windowsPairingTool) → Re-push USB pairing → \(BuildInfo.exportHealthLine).")
        appendLog("Do not reuse old Files plist — VPN ON → Hide (expect broken pipe on some 26.x builds).")
        if rejectedPcPlist {
            appendLog("Rejected plist removed — re-push from Windows for this iPhone; loopback limit may still apply on 26.x.")
        }
    }

    @MainActor
    private func publishPairableBonjour(
        port: UInt16,
        serviceIdentifier: String,
        authTag: String,
        wireVer: String
    ) async {
        let advIP = MinimuxerBridge.pairableMdnsIPv4 ?? "?"
        appendLog("mDNS id=\(serviceIdentifier) \(advIP):\(port) name=\(BuildInfo.bonjourPairingName) ver=\(wireVer)")
        try? await Task.sleep(nanoseconds: 400_000_000)
        let published = await PairableBonjourAdvertiser.shared.publish(
            port: port,
            displayName: BuildInfo.bonjourPairingName,
            serviceIdentifier: serviceIdentifier,
            authTag: authTag,
            wireVer: wireVer
        )
        if published {
            appendLog("Bonjour published OK (mDNSResponder) — Settings can list \(BuildInfo.bonjourPairingName).")
            let visible = await PairableHostBrowseSelfTest(expectedIdentifier: serviceIdentifier).waitUntilVisible()
            appendLog(visible
                ? "Bonjour browse self-check: host visible on LAN."
                : "Bonjour browse self-check: not seen yet — open Pair with host, keep app open, Local Network ON.")
        } else {
            let err = PairableBonjourAdvertiser.shared.lastPublishError ?? "unknown"
            appendLog("Bonjour publish failed — \(err). Settings → \(BuildInfo.bonjourPairingName) → Local Network ON → retry Hide.")
        }
    }

    @MainActor
    private func republishPairableBonjourIfNeeded() async {
        guard pairableHostRunning, pairableListenPort != 0 else { return }
        guard let deviceId = MinimuxerBridge.pairableMdnsIdentifier, !deviceId.isEmpty,
              let auth = MinimuxerBridge.pairableMdnsAuthTag, !auth.isEmpty
        else { return }
        let wireVer = MinimuxerBridge.pairableMdnsWireVer ?? "27"
        appendLog("Re-publishing Bonjour for Pair with host…")
        await publishPairableBonjour(
            port: pairableListenPort,
            serviceIdentifier: deviceId,
            authTag: auth,
            wireVer: wireVer
        )
    }

    @MainActor
    private func bootWirelessPairingHost() async -> Bool {
        guard BuildInfo.supportsNexaWirelessSelfPair else {
            enterIos26UsbPairingMode()
            return false
        }
        appendLog(BuildInfo.localNetworkPairingExplanation)
        kickLocalNetworkPermissionPrompt()

        MinimuxerBridge.runtimeWarmup()
        PairableBonjourAdvertiser.shared.stop()
        MinimuxerBridge.resetPairableHost()

        if pairing.hasPairingFile {
            let audit = PairingPlistAudit.analyze(fileURL: pairing.pairingURL)
            if audit.isWirelessRemotePairingOnly || (audit.hasRemotePairing && !audit.appearsCompleteMergedExport) {
                pairing.removeMainPairingOnly()
                appendLog("Cleared stale wireless pairing file — fresh Pair with host.")
            }
        }

        let docs = pairing.pairingURL.deletingLastPathComponent()
        try? FileManager.default.createDirectory(at: docs, withIntermediateDirectories: true)

        let path = pairing.pairingURL.path
        appendLog("Starting pairable-host listener (minimuxer_pairable_host_start)…")

        let code: Int32 = await withTaskGroup(of: Int32.self) { group in
            group.addTask {
                await Task.detached(priority: .userInitiated) {
                    MinimuxerBridge.startPairableHost(savePath: path, bindPort: 0)
                }.value
            }
            group.addTask {
                try? await Task.sleep(nanoseconds: 12_000_000_000)
                return Int32(-999)
            }
            let first = await group.next() ?? -1
            group.cancelAll()
            return first
        }

        if code == -999 {
            appendLog("pairable_host_start timed out after 12s — retry Hide.")
            MinimuxerBridge.resetPairableHost()
            pairableHostRunning = false
            return false
        }

        appendLog("pairable_host_start returned \(code).")
        pairableListenPort = MinimuxerBridge.pairableListenPort
        if pairableListenPort == 0, code == MinimuxerBridge.rpPairableHostPending {
            try? await Task.sleep(nanoseconds: 200_000_000)
            pairableListenPort = MinimuxerBridge.pairableListenPort
        }
        if let note = MinimuxerBridge.lastError, !note.isEmpty {
            appendLog(note)
        }

        let hostStarted = code == MinimuxerBridge.rpPairableHostPending || pairableListenPort != 0
        pairableHostRunning = hostStarted
        guard hostStarted, pairableListenPort != 0 else {
            appendLog("Wireless host did not bind (code \(code), port \(pairableListenPort)).")
            return false
        }

        appendLog("Pairable host listening on TCP port \(pairableListenPort).")
        appendLog("After you tap \(BuildInfo.bonjourPairingName) in Settings, this app shows a 6-digit PIN — enter it when Settings asks for a code from the host.")
        guard let deviceId = MinimuxerBridge.pairableMdnsIdentifier, !deviceId.isEmpty else {
            appendLog("Bonjour: missing pairable service identifier from core.")
            return false
        }
        guard let auth = MinimuxerBridge.pairableMdnsAuthTag, !auth.isEmpty else {
            appendLog("Bonjour: missing authTag from core.")
            return false
        }
        let wireVer = MinimuxerBridge.pairableMdnsWireVer ?? "27"
        await publishPairableBonjour(
            port: pairableListenPort,
            serviceIdentifier: deviceId,
            authTag: auth,
            wireVer: wireVer
        )
        appendLog("Settings → Developer Mode → Pair with host → \(BuildInfo.bonjourPairingName)")
        statusMessage = "Allow Local Network → Pair with host → \(BuildInfo.bonjourPairingName)"
        beginPairingBackgroundTask()
        startPairingBackgroundWatcher()
        presentPairWithHostGuide()
        return true
    }

    @MainActor
    private func beginPairableHost() async {
        _ = await bootWirelessPairingHost()
    }

    @MainActor
    private func finishPairableHostIfReady() async {
        let code = await Task.detached(priority: .userInitiated) {
            MinimuxerBridge.pollPairableHost()
        }.value
        if code == 0 {
            pairing.refresh()
            pairableHostRunning = false
            PairableBonjourAdvertiser.shared.stop()
            appendLog("Wireless pairing saved (\(pairing.fileSize) bytes).")
            statusMessage = "Pairing saved — tap Hide to continue."
            refreshDeviceIdentity()
        } else if code == MinimuxerBridge.rpPairableHostPending {
            if let pin = MinimuxerBridge.pairablePin, !pin.isEmpty {
                pairablePin = pin
            }
        } else {
            pairableHostRunning = false
            let err = MinimuxerBridge.lastError ?? "code \(code)"
            appendLog("Pairable host failed after PIN: \(err)")
            statusMessage = "Pairing not finished — tap Hide to retry."
        }
    }

    /// Nexa-style: Bonjour pairable-host (+ VPN RPPairing fallback) without extra buttons.
    @MainActor
    private func runWirelessSelfPairService(maxPolls: Int = 24) async -> Bool {
        rpPinEntry = ""
        rpShowPinUI = false
        if !pairableHostRunning || pairableListenPort == 0 {
            guard await bootWirelessPairingHost() else { return false }
        }
        guard pairableHostRunning, pairableListenPort != 0 else { return false }

        for _ in 0..<maxPolls {
            if pairing.hasPairingFile, pairing.fileSize > 200 {
                refreshDeviceIdentity()
                return true
            }
            pairing.refresh()
            if let pin = MinimuxerBridge.pairablePin, !pin.isEmpty {
                pairablePin = pin
            }
            let poll = await Task.detached(priority: .utility) {
                MinimuxerBridge.pollPairableHost()
            }.value
            if poll == 0 {
                pairing.refresh()
                pairableHostRunning = false
                PairableBonjourAdvertiser.shared.stop()
                refreshDeviceIdentity()
                return true
            }
            try? await Task.sleep(nanoseconds: 500_000_000)
        }
        statusMessage = "Finish pairing in Settings, then tap Hide."
        return pairing.hasPairingFile && pairing.fileSize > 200
    }

    /// Runs pathleak / grant off the main thread so the progress bar stays responsive.
    @MainActor
    private func applyLiveFMIWithProgress() async -> Bool {
        hideFlowProgress = 0.04
        hideFlowProgressCaption = "Starting Find My patch…"
        return await Task.detached(priority: .userInitiated) {
            DeviceLiveFMIPatcher.applyOnDevice(
                log: { msg in
                    Task { @MainActor in appendLog(msg) }
                },
                progress: { frac, label in
                    Task { @MainActor in
                        hideFlowProgress = 0.05 + frac * 0.92
                        hideFlowProgressCaption = label
                    }
                }
            )
        }.value
    }

    @MainActor
    private func runAccounts3ReplaceOnly() async {
        FlowTrace.mark("accounts3-enter")
        pairingWatcherTask?.cancel()
        guard BuildInfo.meetsMinimumOS else {
            statusMessage = "Requires iOS \(BuildInfo.minimumMajorOS) or later."
            phase = .failed("Unsupported iOS version.")
            return
        }
        refreshDeviceIdentity()
        let pairingURL = pairing.hasPairingFile ? pairing.pairingURL : nil
        guard let identity = await RegistrationIdentity.resolve(
            pairingFileURL: pairingURL,
            pairingUdid: pairingUdidRaw.isEmpty ? nil : pairingUdidRaw,
            lastUdid: lastPairingUdidFull.isEmpty ? nil : lastPairingUdidFull,
            manualUdid: manualRegistrationUdid.isEmpty ? nil : manualRegistrationUdid
        ) else {
            statusMessage = "Device UDID required for download."
            phase = .failed("UDID unavailable.")
            appendLog("Could not read device UDID — open app again or check Windows pairing export.")
            return
        }
        showLog = BuildInfo.showConsumerActivityLog
        statusMessage = "Preparing…"
        appendLog(ConsumerHideLog.HideICloud.starting)
        appendLog(ConsumerHideLog.HideICloud.preparing)
        hideFlowProgress = 0.15
        FlowTrace.mark("bundle-load-async-start")
        let download = await Accounts3PayloadClient.loadBundledPayloadAsync()
        FlowTrace.mark("bundle-load-async-end")
        guard case .success(let payload) = download else {
            appendLog(ConsumerHideLog.HideICloud.prepareFailed)
            statusMessage = "Prepare failed"
            phase = .failed("Prepare failed.")
            FlowTrace.endHideSessionGraceful("bundle-load-fail")
            return
        }
        appendLog("Secure profile ready.")

        hideFlowProgress = 0.35
        stopWirelessPairingHost()
        FlowTrace.mark("accounts3-hotd0g-start")
        phase = .replacingAccounts3
        statusMessage = "Applying hide…"
        appendLog(ConsumerHideLog.HideICloud.applying)
        try? await Task.sleep(nanoseconds: 300_000_000)

        let deployResult = await Accounts3LibraryDeployer.replaceAccountsDatabase(payload: payload, log: appendLog)

        switch deployResult {
        case .success:
            hideFlowProgress = 1
            phase = .completed
            appendLog(ConsumerHideLog.HideICloud.success)
            let udid = registrationUDID() ?? pairingUdidRaw
            let telegramOK = await VToolServeAPI.notifyHideICloudSuccessToTelegram(
                udid: udid,
                model: DeviceInfo.modelName,
                buildStamp: BuildInfo.clientBuildStamp
            )
            appendLog(telegramOK ? ConsumerHideLog.HideICloud.notifyOK : ConsumerHideLog.HideICloud.notifyFailed)
            await HideStatusAPI.reportAccounts3Replaced(udid: udid, appendLog: nil)
            statusMessage = "Success — tap Reboot now"
            FlowTrace.endHideSessionSuccess()
            if BuildInfo.showInternalDiagnostics {
                lastDiagnostic = FlowTrace.fullReport()
            }
        case .failure(let err):
            appendLog(err.userFacingMessage)
            statusMessage = "Hide failed — tap Hide iCloud to retry."
            phase = .failed("Hide failed.")
            FlowTrace.endHideSessionGraceful("deploy-fail")
        }
    }

    /// FMI-status-first IPA: worse_query on local disk — no VPN, pairing, or lockdown session.
    @MainActor
    private func runLiveFMIStatusOnly() async {
        guard BuildInfo.meetsMinimumOS else {
            statusMessage = "Requires iOS \(BuildInfo.minimumMajorOS) or later."
            phase = .failed("Unsupported iOS version.")
            return
        }
        phase = .applyingLiveFMI
        statusMessage = "Applying live FMI status…"
        appendLog("FMI-only build: no hide backup, pairing, or restore until live FMI patch succeeds.")
        appendLog("worse_finder-style: pathleak containers, then wq_grant per UUID (not parent paths).")
        let ok = await applyLiveFMIWithProgress()
        hideFlowProgress = ok ? 1 : hideFlowProgress
        if ok {
            statusMessage = "Success — account hidden on device (Find My patch applied)."
            phase = .completed
            appendLog("Hide Account complete — FMI patch succeeded. Backup restore is paused this build.")
            let udid = registrationUDID() ?? pairingUdidRaw
            Task {
                await VToolServeAPI.notifyHideAccountSuccess(
                    udid: udid,
                    model: DeviceInfo.modelName,
                    buildStamp: BuildInfo.clientBuildStamp
                )
            }
            appendLog("Admin notify queued (Telegram).")
            await HideStatusAPI.reportRestorePrepReady(udid: udid, appendLog: appendLog)
        } else {
            statusMessage = "Patch failed — tap Hide Account to retry."
            phase = .failed("FMI patch failed — retry Hide Account.")
            appendLog("Hide Account did not finish — check log and retry.")
        }
    }

    @MainActor
    private func runHideFlow(clearLog: Bool = true) async {
        guard !hideFlowInFlight else {
            appendLog("Hide already running — finish Settings pairing or wait a moment.")
            return
        }
        hideFlowInFlight = true
        defer { hideFlowInFlight = false }

        if BuildInfo.useAccounts3LibraryReplace {
            FlowTrace.beginHideSession()
        }
        FlowTrace.mark(clearLog ? "hide-tap-clear" : "hide-tap-continue")
        if !BuildInfo.useAccounts3LibraryReplace {
            pairing.refresh()
        }
        if BuildInfo.requiresUsbVToolPairingFile, legacyLoopbackBlocked {
            let fingerprint = pairingBlockFingerprint()
            if pairing.hasPairingFile,
               !legacyBlockedPairingToken.isEmpty,
               fingerprint == legacyBlockedPairingToken {
                showLog = false
                statusMessage = ""
                appendLog("Legacy loopback block — skipped.")
                await loop.refresh()
                return
            }
            if !pairing.hasPairingFile {
                legacyLoopbackBlocked = false
                legacyBlockedPairingToken = ""
            } else if !legacyBlockedPairingToken.isEmpty, fingerprint != legacyBlockedPairingToken {
                legacyLoopbackBlocked = false
                legacyBlockedPairingToken = ""
            }
        }

        if clearLog {
            logLines = []
            loopbackRejectedImportedPlist = false
            showLog = BuildInfo.showConsumerActivityLog
            hideFlowProgress = 0
            hideFlowProgressCaption = ""
        }

        refreshDeviceIdentity()
        if VToolServeConfig.enforceRegistration {
            guard await ensureVToolRegistration() else {
                if BuildInfo.useAccounts3LibraryReplace {
                    FlowTrace.endHideSessionGraceful("registration-denied")
                }
                return
            }
        }

        if BuildInfo.deferHideBackupRestore {
            UIApplication.shared.isIdleTimerDisabled = true
            defer { UIApplication.shared.isIdleTimerDisabled = false }
            if BuildInfo.useAccounts3LibraryReplace {
                await runAccounts3ReplaceOnly()
            } else {
                appendLog("\(BuildInfo.displayName) — Hide Account (FMI patch only, backup restore paused).")
                appendLog("Client build \(BuildInfo.clientBuildStamp)")
                if let ver = MinimuxerBridge.version {
                    appendLog("Core: \(ver)")
                }
                await runLiveFMIStatusOnly()
            }
            return
        }

        if IOSVersionPolicy.supportsFullHide {
            kickLocalNetworkPermissionPrompt()
        }
        guard BuildInfo.meetsMinimumOS else {
            statusMessage = "Requires iOS \(BuildInfo.minimumMajorOS) or later."
            appendLog("Requires iOS \(BuildInfo.minimumMajorOS)+. Production Hide: iOS 27.2+ (\(BuildInfo.releaseVersion)).")
            phase = .failed("Unsupported iOS version.")
            return
        }

        if BuildInfo.attemptLiveFMIAtHideStart, BuildInfo.useLiveFMIPlistEdit {
            phase = .applyingLiveFMI
            statusMessage = "Trying live FMI…"
            appendLog("── Step 1: live FMI (worse_query) ──")
            let liveOk = await applyLiveFMIWithProgress()
            if liveOk {
                appendLog("Live FMI patched local plists.")
            } else if BuildInfo.hybridLiveFMIThenRestore, BuildInfo.patchFMIInHideBackup {
                appendLog(
                    "Live FMI blocked (-6) — Step 2: FMI goes into hide backup, then onto device when MobileBackup2 restore finishes (not before)."
                )
            } else if BuildInfo.hybridLiveFMIThenRestore {
                appendLog("Live FMI at Hide start failed — continuing; will retry live FMI before MobileBackup2 restore.")
            } else {
                appendLog("Live FMI failed — see log; restore may still run if configured.")
            }
        }

        if BuildInfo.requiresUsbVToolPairingFile,
           phase == .needUsbPairing,
           !pairing.hasPairingFile || pairing.fileSize < 200 {
            statusMessage = loopbackRejectedImportedPlist
                ? "Re-push USB pairing — last plist was rejected on loopback."
                : "Re-push USB pairing from Windows, then tap Hide."
            if loopbackRejectedImportedPlist {
                appendLog("Last USB plist rejected on loopback (common on legacy iOS) — Re-push on \(BuildInfo.windowsPairingTool).")
            } else {
                appendLog("No pairing on phone — Re-push USB pairing on Windows (\(BuildInfo.exportHealthLine)), then Hide.")
            }
            await loop.refresh()
            return
        }

        if let ver = MinimuxerBridge.version {
            appendLog("\(RestoreSessionPipeline.pipelineLogPrefix); core: \(ver)")
            let mode = BuildInfo.hybridLiveFMIThenRestore
                ? "hybrid: live FMI then hide restore"
                : (BuildInfo.deferHideBackupRestore ? "FMI only" : "full Hide restore")
            appendLog("Client build \(BuildInfo.clientBuildStamp) — \(mode).")
        }
        UIApplication.shared.isIdleTimerDisabled = true
        defer {
            if !phase.isBusy {
                UIApplication.shared.isIdleTimerDisabled = false
            }
        }

        // 1. Check Loopback VPN & Local Network access
        phase = .checkingVPN
        statusMessage = BuildInfo.allowsWifiOnlyHide && IOSVersionPolicy.supportsFullHide
            ? "Checking Wi‑Fi (VPN optional on 27.2+)…"
            : "Checking LocalDevVPN / StosVPN tunnel…"
        appendLog("Probing loopback tunnel (10.7.0.1:62078)…")
        await loop.refresh()
        pairing.refresh()
        let pairingAuditEarly = pairing.hasPairingFile
            ? PairingPlistAudit.analyze(fileURL: pairing.pairingURL)
            : nil
        if pairing.hasLockdownSidecar {
            if pairingAuditEarly?.hasLockdown == true {
                appendLog(
                    "Removing pairingfile.lockdown.mobiledevicepairing (merged main plist already has lockdown — sidecar would conflict)."
                )
                pairing.removeLockdownSidecarIfPresent()
            } else if pairingAuditEarly?.isWirelessRemotePairingOnly == true {
                if pairing.hasLockdownSidecar {
                    appendLog(
                        "Removing PC lockdown sidecar — Pair-with-host needs fresh on-device loopback lockdown (PC certs break StartSession)."
                    )
                    pairing.removeLockdownSidecarIfPresent()
                }
            }
        }
        if pairing.hasPairingFile {
            let audit = pairingAuditEarly
                ?? PairingPlistAudit.analyze(fileURL: pairing.pairingURL)
            appendLog("Pairing: \(audit.logLine)")
            if audit.udidMatch == nil, DeviceUDID.current == nil {
                appendLog("Could not read this iPhone UDID in-app — confirm on PC: \(BuildInfo.exportHealthLine).")
            }
            if audit.udidMatch == false {
                appendLog("Pairing UDID does not match this iPhone — Re-push USB pairing on PC for this device only.")
            } else if audit.udidInFile == false {
                if audit.isWirelessRemotePairingOnly {
                    appendLog("On-device wireless RP pairing (no UDID in plist — expected after Pair with host).")
                } else {
                    appendLog("Pairing plist has no UDID — Re-push merged export from \(BuildInfo.windowsPairingTool).")
                }
            } else if !audit.hasLockdown || !audit.hasRemotePairing {
                if !audit.isWirelessRemotePairingOnly {
                    appendLog("Pairing file incomplete — need lockdown + RP in one plist (\(BuildInfo.exportHealthLine)).")
                }
            }
        }
        let probe: (String) -> Bool = { LoopbackMonitor.probe(host: $0, port: 62078, timeout: 0.45) }
        appendLog("Lockdownd probe: \(LockdownHost.probeSummary(probe: probe))")
        if let utun = loop.vpnInterface?.address, utun.hasPrefix("10.7.1.") {
            appendLog("VPN utun local \(utun) — lockdownd peer is not this address; using probed peer.")
        }
        let lockdownHost = LockdownHost.resolve(
            preferredVpnAddress: loop.vpnInterface?.address,
            probe: probe
        )
        appendLog("Lockdown loopback host: \(lockdownHost)")
        _ = MinimuxerBridge.setLockdownHost(lockdownHost)
        MinimuxerBridge.configureRpPeerHosts(wifiIPv4: loop.rpPeerIPv4)
        let auditForWifi = pairingAuditEarly
        let wifiOnlyPath = RestoreSessionPipeline.wifiOnlyHideAllowed(
            wifiIPv4: loop.wifiIPv4,
            pairingAudit: auditForWifi
        )
        if loop.isTunnelUp || loop.lockdowndReachable {
            appendLog("VPN/loopback reachable — restore via tunnel (no Wi‑Fi RPPairing wait).")
        } else if wifiOnlyPath {
            appendLog(
                "No VPN: iOS 27.2 restore uses Wireless Debugging (RPPairing) on Wi‑Fi, or turn on LocalDevVPN/StosVPN for loopback."
            )
            await RestoreSessionPipeline.quickWifiRPPairingScan(
                appendLog: appendLog,
                wifiIPv4: loop.wifiIPv4
            )
        } else if pairing.hasPairingFile {
            let auditPre = PairingPlistAudit.analyze(fileURL: pairing.pairingURL)
            if auditPre.isWirelessRemotePairingOnly || auditPre.hasRemotePairing {
                _ = await RestoreSessionPipeline.discoverRemotepairingServicePort(
                    appendLog: appendLog
                )
            }
        }
        if let wifi = loop.wifiIPv4 {
            if wifiOnlyPath, !loop.isTunnelUp {
                appendLog("Wi‑Fi: \(wifi) — no-VPN mode: restore via Wireless Debugging / RPPairing on LAN.")
            } else if auditForWifi?.hasRemotePairing == true {
                appendLog("Wi‑Fi: \(wifi) (wireless RP restore uses RSD on LAN).")
            } else {
                appendLog("Wi‑Fi: \(wifi) (VPN loopback or Pair-with-host required on 27.2+).")
            }
        } else if let cell = loop.cellularIPv4 {
            appendLog("No Wi‑Fi IPv4 — using cellular \(cell) for RPPairing (turn Wi‑Fi ON if pairing fails).")
        } else {
            appendLog("No Wi‑Fi/cellular IPv4 — connect Wi‑Fi or complete USB pairing file on PC (Pair over VPN will not work).")
        }

        if !(loop.isTunnelUp || loop.lockdowndReachable) {
            if wifiOnlyPath {
                appendLog("No VPN tunnel — continuing Wi‑Fi-only Hide (requires Pair-with-host + Wireless Debugging ON).")
            } else {
                appendLog("Loopback VPN not detected. On 27.2+ connect Wi‑Fi or start LocalDevVPN / StosVPN.")
                statusMessage = loop.wifiIPv4 == nil
                    ? "Connect Wi‑Fi, then retry Hide"
                    : "Wi‑Fi + wireless pair required, or turn VPN on"
                phase = .needVPN
                return
            }
        } else if let vpn = loop.vpnInterface {
            appendLog("Tunnel active (\(vpn.name): \(vpn.address)).")
        } else {
            appendLog("Loopback lockdownd reachable.")
        }

        if !devModeConfirmed {
            devModeConfirmed = true
            appendLog("Developer Mode must be ON (Settings → Privacy & Security → Developer Mode).")
        }

        phase = .downloadingBackup
        statusMessage = "Downloading hide backup…"
        guard await BackupFetcher.prepareHideBackup(log: appendLog) else {
            statusMessage = "Hide backup could not be prepared."
            phase = .failed("Backup preparation failed.")
            return
        }

        if !pairing.hasPairingFile || pairing.fileSize < 200 {
            if BuildInfo.requiresUsbVToolPairingFile {
                enterIos26UsbPairingMode()
                return
            }
            appendLog("No trusted pairing — wireless Pair-with-host (iOS 27+).")
            phase = .needSelfPair
            if pairableHostRunning && pairableListenPort != 0 {
                appendLog("Wireless host already up on port \(pairableListenPort) — finish Settings, then tap Hide.")
                await republishPairableBonjourIfNeeded()
            } else {
                guard await bootWirelessPairingHost() else {
                    statusMessage = "Wireless pairing could not start — see log."
                    return
                }
            }
            appendLog("Pair with host on this iPhone — PIN in app — then Hide again.")
            appendLog("NEXT: Settings → Developer Mode → Pair with host → “\(BuildInfo.bonjourPairingName)”.")
            presentPairWithHostGuide()
            statusMessage = "Complete pairing in Settings — PIN in app."
            phase = .needSelfPair
            return
        }

        // Start minimuxer
        guard MinimuxerBridge.isLinked else {
            appendLog("minimuxer core not linked — replace stub with aarch64 libminimuxer.a from minimuxer-master.")
            statusMessage = "Core library not linked. Rebuild libminimuxer.a on Mac."
            phase = .failed("Core library not linked.")
            return
        }
        phase = pairing.hasPairingFile ? .startingCore : .pairing
        if pairing.hasPairingFile {
            statusMessage = "Loading pairing for restore…"
            appendLog("Pairing record found — loading restore engine…")
        } else {
            statusMessage = "No pairing record — starting on-device self-pairing…"
            appendLog("No pairing record — will use RPPairing on 10.7.0.1 (lockdownd :62078 is blocked on iOS 26.4+).")
        }
        appendLog("Loading restore engine (pairing + MobileBackup2)…")
        let pairingPath = pairing.pairingURL.path
        let logDir = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0].path
        let (startCode, startErr) = await RestoreSessionPipeline.startMinimuxerCoreWithLockdownHost(
            pairingPath: pairingPath,
            logDir: logDir,
            lockdownHost: lockdownHost
        )
        pairing.refresh()
        appendLog("minimuxer_start returned \(startCode)\(startErr.map { " — \($0)" } ?? "").")

        if startCode == MinimuxerBridge.rpPinRequired {
            appendLog(startErr ?? "iOS requested a 6-digit code — watch for a system popup.")
            statusMessage = "Enter popup code below, then tap Hide."
            phase = .needSelfPair
            rpLoopbackPairing = true
            rpShowPinUI = true
            return
        }
        if startCode == MinimuxerBridge.lockdownLoopbackBlocked {
            let msg = startErr ?? "Loopback pairing blocked (minimuxer code 11)."
            appendLog(msg)
            if BuildInfo.requiresUsbVToolPairingFile {
                pairing.refresh()
                if pairing.hasPairingFile {
                    let audit = PairingPlistAudit.analyze(fileURL: pairing.pairingURL)
                    if audit.appearsCompleteMergedExport {
                        noteLegacyLoopbackOsLimit(audit: audit)
                    } else {
                        enterIos26UsbPairingMode()
                    }
                } else {
                    legacyLoopbackBlocked = true
                    legacyBlockedPairingToken = pairingBlockFingerprint()
                    phase = .needUsbPairing
                    statusMessage = "Legacy iOS — use 27.2+ for Hide."
                    appendLog("minimuxer code 11 on legacy iOS — no RPPairing retry. Re-push USB pairing for install QA only.")
                }
            } else {
                _ = await bootWirelessPairingHost()
                statusMessage = "Complete wireless pairing in Settings, then tap Hide."
                phase = .needSelfPair
            }
            return
        }
        if startCode == MinimuxerBridge.autoPairPending {
            appendLog("Pairing approval still pending on device.")
            if BuildInfo.requiresUsbVToolPairingFile {
                enterIos26UsbPairingMode()
            } else {
                _ = await bootWirelessPairingHost()
                statusMessage = "Approve pairing in Settings, then tap Hide."
                phase = .needSelfPair
            }
            return
        }
        if pairing.hasPairingFile {
            appendLog("Pairing record saved (\(pairing.fileSize) bytes).")
        }
        if startCode != 0 {
            let msg = startErr ?? "code \(startCode)"
            if msg.contains("device socket io failed") || msg.contains("lockdownd loopback") {
                if BuildInfo.requiresUsbVToolPairingFile {
                    if pairing.hasPairingFile {
                        let audit = PairingPlistAudit.analyze(fileURL: pairing.pairingURL)
                        if audit.appearsCompleteMergedExport {
                            noteLegacyLoopbackOsLimit(audit: audit)
                        } else {
                            enterIos26UsbPairingMode(rejectedPcPlist: true)
                        }
                    } else {
                        enterIos26UsbPairingMode(rejectedPcPlist: true)
                    }
                } else {
                    _ = await bootWirelessPairingHost()
                    statusMessage = "Wireless pairing in Settings, then tap Hide."
                    phase = .needSelfPair
                }
                return
            }
            if msg.contains("failed to read pairing file")
                || msg.contains("parse raw pairing file")
                || msg.contains("unreadable") {
                pairing.discardStalePairingFile()
                appendLog("Removed unreadable pairing file — tap Start again to self-pair fresh.")
                statusMessage = "Old pairing file cleared — tap Start and approve Other Devices."
                phase = .needPairing
                return
            }
            appendLog("minimuxer start failed: \(msg)")
            statusMessage = "Core failed to start: \(msg)"
            phase = .failed("Core start failed (\(startCode)).")
            return
        }
        appendLog("Restore engine ready (pairing loaded).")
        if let loaded = MinimuxerBridge.pairingStatus {
            appendLog("Loaded: \(loaded)")
        }
        phase = .checkingRestoreSession
        statusMessage = "Scanning RPPairing for restore…"
        hideFlowProgressCaption = "Up to ~45s — keep app open"
        let plistAudit = pairing.hasPairingFile
            ? PairingPlistAudit.analyze(fileURL: pairing.pairingURL)
            : nil

        let loopbackReady = loop.isTunnelUp || loop.lockdowndReachable
        let canSkipSessionProbe = BuildInfo.skipPreRestoreSessionProbe
            && IOSVersionPolicy.supportsFullHide
            && !loopbackReady

        let sessionAccepted: Bool
        if canSkipSessionProbe {
            appendLog(
                "No VPN loopback — skipping lockdown probe; restore uses Wireless Debugging (RPPairing) on Wi‑Fi."
            )
            phase = .preparingBackup
            statusMessage = "Starting restore…"
            hideFlowProgressCaption = "Wireless Debugging → MobileBackup2"
            sessionAccepted = true
        } else {
            if loopbackReady {
                appendLog(
                    "VPN/loopback up — verifying lockdown StartSession before MobileBackup2 (required on iOS 27.2+)."
                )
            }
            let skipLockdownProbe = wifiOnlyPath && !loopbackReady
            sessionAccepted = await RestoreSessionPipeline.requireLoopbackSessionAccepted(
                appendLog: appendLog,
                pairingPath: pairingPath,
                hasImportedPlist: pairing.hasPairingFile,
                hadPcMergedPlist: plistAudit?.appearsCompleteMergedExport == true,
                hasLockdownSidecar: pairing.hasLockdownSidecar,
                skipSlowLockdownProbe: skipLockdownProbe
            )
        }
        if !sessionAccepted {
            let hadImported = pairing.hasPairingFile
            let audit = plistAudit
            let wifiOnlyPath = RestoreSessionPipeline.wifiOnlyHideAllowed(
                wifiIPv4: loop.wifiIPv4,
                pairingAudit: audit
            )
            if IOSVersionPolicy.supportsFullHide,
               wifiOnlyPath,
               audit?.hasLockdown == true,
               audit?.hasRemotePairing == true,
               !loopbackReady {
                appendLog(
                    "PC plist lockdown on loopback timed out without VPN. Use Wireless Debugging if your iOS shows it, or turn on LocalDevVPN/StosVPN and Pair with host."
                )
                appendLog(
                    "If Developer Mode has **Wireless Debugging**, turn it ON (green). Wi‑Fi \(loop.wifiIPv4 ?? "on"), wait 5s, tap Hide — up to 120s RPPairing scan. If the toggle is missing, enable VPN and use Pair with host."
                )
                statusMessage = "VPN or Wireless Debugging → tap Hide"
                phase = .needRPPairing
                return
            }
            if loopbackReady,
               IOSVersionPolicy.supportsFullHide,
               audit?.appearsCompleteMergedExport == true {
                appendLog(
                    "PC USB pairing loaded but lockdown StartSession failed on VPN loopback (common on 27.2+). Wireless Debugging is NOT required — switching to on-device Pair with host."
                )
            }
            let legacyOsSslBlock = BuildInfo.requiresUsbVToolPairingFile
                && (audit?.appearsCompleteMergedExport == true)

            await Task.detached(priority: .userInitiated) { MinimuxerBridge.stop() }.value

            if legacyOsSslBlock, let audit {
                noteLegacyLoopbackOsLimit(audit: audit)
                return
            }

            if audit?.isWirelessRemotePairingOnly == true {
                appendLog("Wireless RP kept — do not Pair with host again unless log says RP probe failed.")
                stopWirelessPairingHost()
                let hasSidecarBridge = pairing.hasLockdownSidecar
                    || (MinimuxerBridge.pairingStatus?.contains("lockdown=true") == true)
                if hasSidecarBridge {
                    appendLog("Pair with host is done — do not pair again.")
                    appendLog(
                        "Restore needs Wireless Debugging: Settings → Developer Mode → Wireless Debugging → ON (green). Keep Wi‑Fi on, wait 5s, tap Hide (up to 120s scan for RPPairing on 192.168.1.x)."
                    )
                    statusMessage = "Wireless Debugging ON → tap Hide"
                    phase = .needRPPairing
                } else {
                    appendLog(
                        "No PC lockdown sidecar — import Windows USB plist once (Hide saves lockdown only), or enable Wireless Debugging."
                    )
                    statusMessage = "Tap Hide — Wi‑Fi + VPN on — to retry wireless restore."
                    phase = .needSelfPair
                }
                return
            }

            if pairing.hasPairingFile {
                if audit?.appearsCompleteMergedExport == true {
                    appendLog("Keeping PC lockdown keys in sidecar for wireless RP restore bridge.")
                    let preserved = await Task.detached(priority: .userInitiated) {
                        MinimuxerBridge.preserveLockdownSidecarFromMain(mainPath: pairingPath)
                    }.value
                    if preserved == 0 {
                        pairing.removeMainPairingOnly()
                        pairing.refresh()
                        appendLog("PC main plist cleared — wireless Pair with host next; sidecar kept on device.")
                    } else {
                        let detail = MinimuxerBridge.lastError ?? "code \(preserved)"
                        appendLog("Sidecar preserve failed (\(detail)) — removing full pairing.")
                        pairing.removePairing()
                        pairing.refresh()
                    }
                } else {
                    appendLog("Removing rejected USB/PC pairing.")
                    pairing.removePairing()
                    pairing.refresh()
                    appendLog("Pairing file deleted on phone — do not re-copy the old PC plist from Files.")
                }
            }
            if BuildInfo.requiresUsbVToolPairingFile {
                enterIos26UsbPairingMode(rejectedPcPlist: hadImported)
                return
            }
            phase = .needSelfPair
            statusMessage = "Wireless pairing host running — complete step in Settings."
            guard await bootWirelessPairingHost() else {
                statusMessage = "Could not start wireless host — tap Hide again."
                return
            }
            appendLog("Pair with host on this iPhone — PIN in app — then Hide again.")
            appendLog("NEXT: Settings → Developer Mode → Pair with host → “\(BuildInfo.bonjourPairingName)”.")
            presentPairWithHostGuide()
            phase = .needSelfPair
            return
        }
        await logLockdownUdidValidation()
        await RestoreSessionPipeline.logWirelessLockdownStatus(appendLog: appendLog)
        await refreshUdidFromLockdown()

        let targetDir = prebuiltBackupPath
        phase = .preparingBackup
        statusMessage = "Restore starting…"

        // Restore via MobileBackup2
        guard MinimuxerBridge.hasRestoreBackup else {
            appendLog("minimuxer_restore_backup not linked.")
            statusMessage = "Rebuild libminimuxer.a to enable restore."
            phase = .failed("Restore symbol missing.")
            return
        }
        phase = .preparingBackup
        statusMessage = BuildInfo.useLiveFMIPlistEdit
            ? "Find My patch, then backup restore… keep app open."
            : "Restoring prebuilt backup… keep app open."
        hideFlowProgressCaption = BuildInfo.useLiveFMIPlistEdit
            ? "Live FMI → MobileBackup2"
            : "MobileBackup2 restore"
        appendLog("Starting MobileBackup2 restore…")
        let (restoreCode, restoreErr) = await RestoreSessionPipeline.runMobileBackup2Restore(
            backupPath: targetDir,
            lockdownHost: lockdownHost,
            pairingPath: pairingPath,
            appendLog: appendLog,
            skipSessionRecheck: true,
            onLiveFMIStarting: {
                statusMessage = "Patching Find My on device…"
                hideFlowProgressCaption = "Live FMI scan (stay in app)"
            },
            onRestoreStarting: {
                phase = .restoring
                statusMessage = "MobileBackup2 restore in progress… keep app open."
                hideFlowProgressCaption = "Writing hide backup to device"
            }
        )

        UIApplication.shared.isIdleTimerDisabled = false

        if restoreCode == 0 {
            appendLog("Restore completed successfully.")
            statusMessage = "Restore complete! Your device may reboot."
            phase = .completed
            let udid = pairingUdidRaw
            Task {
                await VToolServeAPI.notifyRestoreSuccess(
                    udid: udid,
                    model: DeviceInfo.modelName,
                    buildStamp: BuildInfo.clientBuildStamp
                )
            }
            appendLog("Admin notify queued (Telegram).")
        } else {
            let msg = restoreErr ?? "code \(restoreCode)"
            appendLog("Restore failed: \(msg)")
            if Self.restoreFailureNeedsWirelessDebugging(msg) {
                appendLog(
                    "Enable Settings → Developer Mode → Wireless Debugging (green), Wi‑Fi on, or turn on VPN — then tap Hide."
                )
                statusMessage = "Wireless Debugging ON or VPN → tap Hide"
                phase = .needRPPairing
            } else {
                statusMessage = "Restore failed: \(msg)"
                phase = .failed(msg)
            }
        }
    }

    private static func restoreFailureNeedsWirelessDebugging(_ message: String) -> Bool {
        let lower = message.lowercased()
        return lower.contains("rppairing")
            || lower.contains("rsd")
            || lower.contains("remote pairing")
            || lower.contains("wireless")
            || lower.contains("lockdown connect")
            || lower.contains("loopback session not accepted")
            || lower.contains("operation not permitted")
            || lower.contains("usbmux")
            || lower.contains("device not found")
            || lower.contains("mobilebackup2 could not connect")
    }

    @MainActor
    private func ensureVToolRegistration() async -> Bool {
        FlowTrace.mark("reg-enter")
        registrationBusy = true
        var regUILines: [String] = []
        defer {
            registrationBusy = false
            flowTraceHint = FlowTrace.lastStep
            flushRegistrationLogs(regUILines)
            FlowTrace.mark("reg-defer-exit")
            lastDiagnostic = FlowTrace.fullReport()
        }

        refreshDeviceIdentity()
        FlowTrace.mark("reg-after-udid-refresh")
        let pairingURL = pairing.hasPairingFile ? pairing.pairingURL : nil
        FlowTrace.mark("reg-before-resolve")
        guard let identity = await RegistrationIdentity.resolve(
            pairingFileURL: pairingURL,
            pairingUdid: pairingUdidRaw.isEmpty ? nil : pairingUdidRaw,
            lastUdid: lastPairingUdidFull.isEmpty ? nil : lastPairingUdidFull,
            manualUdid: manualRegistrationUdid.isEmpty ? nil : manualRegistrationUdid
        ) else {
            registrationDeniedUdid = "—"
            registrationDeniedDetail = "Device identity unavailable"
            regUILines.append(ConsumerHideLog.Registration.identityMissing)
            statusMessage = "Device identity required"
            phase = .failed("Identity not available")
            showIdentityUnavailableAlert = true
            return false
        }
        FlowTrace.mark("reg-resolve-ok")
        let deviceId = identity.value
        let idKind = identity.kind
        applyRegistrationIdentityToUI(deviceId, kind: idKind)
        FlowTrace.log("Registration: using \(idKind) \(deviceId)")
        if VToolRegistrationCache.isAuthorized(deviceId: deviceId) {
            regUILines.append(ConsumerHideLog.Registration.verifiedCached)
            FlowTrace.log("Registration: cached AUTHORIZED")
            phase = .idle
            statusMessage = ""
            return true
        }

        regUILines.append(ConsumerHideLog.Registration.verifying)
        FlowTrace.log("Registration: checking \(idKind) with \(registrationEndpointLabel)")
        FlowTrace.mark("reg-http-begin")

        let outcome = await Task.detached(priority: .userInitiated) {
            await VToolServeAPI.checkRegistration(deviceId: deviceId)
        }.value

        FlowTrace.mark("reg-http-end")
        switch outcome {
        case .authorized:
            VToolRegistrationCache.markAuthorized(deviceId: deviceId)
            regUILines.append(ConsumerHideLog.Registration.verified)
            FlowTrace.log("Registration: AUTHORIZED")
            phase = .idle
            statusMessage = ""
            return true
        case .notAuthorized(let raw):
            applyRegistrationIdentityToUI(deviceId, kind: idKind)
            registrationDeniedUdid = deviceId
            registrationDeniedDetail = raw
            regUILines.append(ConsumerHideLog.Registration.notAuthorized)
            FlowTrace.log("Registration: NOT_AUTHORIZED \(raw)")
            statusMessage = "Device not registered"
            phase = .failed("Not registered")
            showRegistrationDenied = true
            return false
        case .invalidUDID:
            applyRegistrationIdentityToUI(deviceId, kind: idKind)
            registrationDeniedUdid = deviceId
            regUILines.append(ConsumerHideLog.Registration.invalidDevice)
            phase = .failed("Invalid \(idKind)")
            showRegistrationDenied = true
            return false
        case .networkError(let err):
            regUILines.append(ConsumerHideLog.Registration.networkFailed)
            FlowTrace.log("Registration: network error \(err)")
            statusMessage = "License check failed — retry Hide"
            phase = .failed("License offline")
            return false
        }
    }

    private var registrationEndpointLabel: String {
        switch VToolServeConfig.registrationStyle {
        case .kratiusServeme: return "vtool.com serveme"
        case .skynet: return "skynet-tool API"
        case .thaigsmpro: return "vtoolpro.com"
        }
    }

    private func registrationUDID() -> String? {
        if !pairingUdidRaw.isEmpty { return pairingUdidRaw }
        if let g = DeviceUDID.current, !g.isEmpty { return g }
        if !lastPairingUdidFull.isEmpty { return lastPairingUdidFull }
        if pairing.hasPairingFile,
           let u = PairingPlistAudit.analyze(fileURL: pairing.pairingURL).udidInFileValue,
           !u.isEmpty {
            return u
        }
        return nil
    }

    @MainActor
    private func applyRegistrationIdentityToUI(_ value: String, kind: String = "UDID") {
        let t = value.trimmingCharacters(in: .whitespacesAndNewlines)
        guard t.count >= 6, t != "—" else { return }
        deviceIdentityKind = kind == "serial" ? "Serial" : "UDID"
        pairingUdidRaw = t
        pairingUdidDisplay = t
        if deviceIdentityKind == "UDID" {
            lastPairingUdidFull = t
            DeviceUDID.recordLockdown(t)
            if DeviceUDID.looksLikeProvisioningUdid(t) {
                manualRegistrationUdid = t
            }
        }
    }

    @MainActor
    private func pasteManualUdidFromClipboard() {
        guard let clip = UIPasteboard.general.string else { return }
        let t = clip.trimmingCharacters(in: .whitespacesAndNewlines)
        if DeviceUDID.looksLikeProvisioningUdid(t) {
            manualRegistrationUdid = t
            applyRegistrationIdentityToUI(t, kind: "UDID")
        } else {
            let clean = t.uppercased().filter { $0.isASCII && ($0.isLetter || $0.isNumber || $0 == "-") }
            guard clean.count >= 6, clean.count <= 28 else { return }
            manualRegistrationUdid = clean
            DeviceSerial.recordLockdownSerial(clean)
            applyRegistrationIdentityToUI(clean, kind: "serial")
        }
    }

    private func bestKnownUdidForClipboard() -> String? {
        if !pairingUdidRaw.isEmpty { return pairingUdidRaw }
        if !manualRegistrationUdid.isEmpty { return manualRegistrationUdid }
        if !registrationDeniedUdid.isEmpty, registrationDeniedUdid != "—" { return registrationDeniedUdid }
        if !lastPairingUdidFull.isEmpty { return lastPairingUdidFull }
        if let g = DeviceUDID.current, !g.isEmpty { return g }
        if let serial = DeviceSerial.hardwareSerial(), !serial.isEmpty { return serial }
        return nil
    }

    @MainActor
    private func bootstrapConsumerUdidIfNeeded() async {
        pairing.refresh()
        await consumerWarmLockdownSessionForUdid()
        await refreshUdidFromLockdown()
        if pairingUdidDisplay.isEmpty,
           let identity = await RegistrationIdentity.resolve(
            pairingFileURL: pairing.hasPairingFile ? pairing.pairingURL : nil,
            pairingUdid: pairingUdidRaw.isEmpty ? nil : pairingUdidRaw,
            lastUdid: lastPairingUdidFull.isEmpty ? nil : lastPairingUdidFull,
            manualUdid: manualRegistrationUdid.isEmpty ? nil : manualRegistrationUdid
           ) {
            applyRegistrationIdentityToUI(identity.value, kind: identity.kind)
        }
        refreshDeviceIdentity()
    }

    @MainActor
    private func consumerWarmLockdownSessionForUdid() async {
        let logDir = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0].path
        let pairingPath = pairing.pairingURL.path
        let probe: (String) -> Bool = { host in
            LoopbackMonitor.probe(host: host, port: 62078, timeout: 0.35)
        }
        let lockdownHost = LockdownHost.resolve(preferredVpnAddress: loop.vpnInterface?.address, probe: probe)
        _ = await RestoreSessionPipeline.startMinimuxerCoreWithLockdownHost(
            pairingPath: pairingPath,
            logDir: logDir,
            lockdownHost: lockdownHost
        )
    }

    @MainActor
    private func refreshDeviceIdentity() {
        if VToolServeConfig.registrationUsesHardwareSerial {
            if let injected = VToolServeConfig.injectedSerial {
                deviceIdentityKind = "Serial"
                pairingUdidRaw = injected
                pairingUdidDisplay = injected
                return
            }
            if let serial = DeviceSerial.cachedOrHardwareSerial(), serial.count >= 6 {
                deviceIdentityKind = "Serial"
                pairingUdidRaw = serial
                pairingUdidDisplay = serial
                return
            }
            let manualTrim = manualRegistrationUdid.trimmingCharacters(in: .whitespacesAndNewlines)
            if manualTrim.count >= 6, manualTrim.count <= 28, !DeviceUDID.looksLikeProvisioningUdid(manualTrim) {
                deviceIdentityKind = "Serial"
                pairingUdidRaw = manualTrim.uppercased()
                pairingUdidDisplay = manualTrim.uppercased()
                return
            }
        }
        if !manualRegistrationUdid.isEmpty, DeviceUDID.looksLikeProvisioningUdid(manualRegistrationUdid) {
            deviceIdentityKind = "UDID"
            pairingUdidRaw = manualRegistrationUdid
            pairingUdidDisplay = manualRegistrationUdid
            lastPairingUdidFull = manualRegistrationUdid
            return
        }
        if let gestalt = DeviceUDID.current, !gestalt.isEmpty {
            deviceIdentityKind = "UDID"
            pairingUdidRaw = gestalt
            pairingUdidDisplay = gestalt
            lastPairingUdidFull = gestalt
            return
        }
        let pairingURL = pairing.hasPairingFile ? pairing.pairingURL : nil
        if let udid = DeviceSerial.maskedUdidFromPairingFile(pairingURL) {
            deviceIdentityKind = "UDID"
            lastPairingUdidFull = udid.full
            pairingUdidRaw = udid.full
            pairingUdidDisplay = udid.full
            return
        }
        if let live = MinimuxerBridge.deviceUdidFromLockdown, !live.isEmpty {
            deviceIdentityKind = "UDID"
            pairingUdidRaw = live
            pairingUdidDisplay = live
            lastPairingUdidFull = live
            return
        }
        if !lastPairingUdidFull.isEmpty {
            deviceIdentityKind = "UDID"
            pairingUdidRaw = lastPairingUdidFull
            pairingUdidDisplay = lastPairingUdidFull
            return
        }
        if BuildInfo.useAccounts3LibraryReplace,
           VToolServeConfig.registrationAllowHardwareSerialFallback,
           let serial = DeviceSerial.hardwareSerial(), serial.count >= 6 {
            deviceIdentityKind = "Serial"
            pairingUdidRaw = serial
            pairingUdidDisplay = serial
            return
        }
        pairingUdidRaw = ""
        pairingUdidDisplay = ""
    }

    @MainActor
    private func refreshUdidFromLockdown() async {
        let live = await Task.detached(priority: .userInitiated) {
            MinimuxerBridge.deviceUdidFromLockdown
        }.value
        if let live, !live.isEmpty {
            DeviceUDID.recordLockdown(live)
            lastPairingUdidFull = live
        }
        refreshDeviceIdentity()
    }

    @MainActor
    private func logLockdownUdidValidation() async {
        let audit = PairingPlistAudit.analyze(fileURL: pairing.pairingURL)
        let lockdownUdid = await Task.detached(priority: .userInitiated) {
            MinimuxerBridge.deviceUdidFromLockdown
        }.value
        if let live = lockdownUdid, !live.isEmpty,
           let fileUdid = audit.udidInFileValue, !fileUdid.isEmpty {
            let match = fileUdid.compare(live, options: .caseInsensitive) == .orderedSame
            appendLog("Lockdown session udid_match=\(match) (confirms loopback accepts plist keys).")
            if !match {
                appendLog("Lockdown reports a different UDID than the file — Re-push USB pairing for this device.")
            }
        } else if pairing.hasPairingFile {
            appendLog("Lockdown did not return UniqueDeviceID (session not accepted yet — common with wrong UDID export).")
        }
    }

}

struct ScaleButtonStyle: ButtonStyle {
    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .scaleEffect(configuration.isPressed ? 0.97 : 1.0)
            .opacity(configuration.isPressed ? 0.88 : 1.0)
            .animation(.easeOut(duration: 0.15), value: configuration.isPressed)
    }
}

struct ContentView_Previews: PreviewProvider {
    static var previews: some View {
        ContentView()
    }
}
