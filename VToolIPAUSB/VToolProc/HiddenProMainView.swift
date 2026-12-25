import SwiftUI
import UIKit
import Combine
import Network
import UserNotifications
import WebKit

enum HiddenTab: String, CaseIterable {
    case dashboard = "Dashboard"
    case history = "History"
    case settings = "Settings"
}

struct UsbCommandPayload: Codable {
    let action: String
    let mask: UInt32?
    let serial: String?
    let reboot: Bool?
}

/// Same palette as the Windows tool.
private enum UsbTheme {
    static let bg = Color(red: 238.0 / 255.0, green: 242.0 / 255.0, blue: 246.0 / 255.0)
    static let card = Color.white
    static let cardInner = Color(red: 248.0 / 255.0, green: 250.0 / 255.0, blue: 252.0 / 255.0)
    static let cardBorder = Color(red: 226.0 / 255.0, green: 232.0 / 255.0, blue: 240.0 / 255.0)
    static let track = Color(red: 241.0 / 255.0, green: 245.0 / 255.0, blue: 249.0 / 255.0)
    static let accent = Color(red: 10.0 / 255.0, green: 132.0 / 255.0, blue: 255.0 / 255.0)
    static let ink = Color(red: 15.0 / 255.0, green: 23.0 / 255.0, blue: 42.0 / 255.0)
    static let muted = Color(red: 100.0 / 255.0, green: 116.0 / 255.0, blue: 139.0 / 255.0)
    static let green = Color(red: 21.0 / 255.0, green: 128.0 / 255.0, blue: 61.0 / 255.0)
    static let red = Color(red: 220.0 / 255.0, green: 38.0 / 255.0, blue: 38.0 / 255.0)
    static let purple = Color(red: 124.0 / 255.0, green: 58.0 / 255.0, blue: 237.0 / 255.0)
    static let sky = Color(red: 2.0 / 255.0, green: 132.0 / 255.0, blue: 199.0 / 255.0)
    static let rose = Color(red: 225.0 / 255.0, green: 29.0 / 255.0, blue: 72.0 / 255.0)
}

@MainActor
final class UsbReceiverManager: ObservableObject {
    static let shared = UsbReceiverManager()

    private let serialStorageKey = "thaihiddenpro_serial"
    private let pairedStorageKey = "thaihiddenpro_paired"

    @Published var serial: String = ""
    @Published var isAuthorized: Bool = false
    @Published var isBusy: Bool = false
    @Published var registrationNetworkError: String = ""
    @Published var registrationDeniedDetail: String = ""
    @Published var bannerText: String = "Reading serial from device..."
    @Published var bannerIsError: Bool = false
    @Published var showBanner: Bool = true
    @Published var syncCompleted: Bool = false
    @Published var syncProgress: Double = 0.0
    @Published var syncStatusTitle: String = "Ready for Desktop Sync"
    @Published var syncStatusSubtitle: String = "Keep this screen open and click Start on your PC"

    @Published var deviceInfoSubtitle: String = "Unactivated"
    @Published var skipMdmSubtitle: String = "Bypass Profile"
    @Published var dryRunSubtitle: String = "Safe Read-only"
    @Published var forceFmiSubtitle: String = "Hidden account"

    @Published var logs: [String] = ["Session initialized. Waiting for desktop sync."]
    @Published var usbFilesDetected: [String] = []

    private var didAutoInit = false
    private var pollTimer: Timer?
    private var progressTimer: Timer?
    private var targetProgress: Double = 0.0
    private let pairingStore = PairingStore()

    private func startSmoothProgress(initial: Double = 0.05) {
        progressTimer?.invalidate()
        syncProgress = initial
        targetProgress = max(initial, 0.12)
        let timer = Timer(timeInterval: 0.16, repeats: true) { [weak self] _ in
            Task { @MainActor [weak self] in
                guard let self, self.isBusy else { return }
                let cap = min(0.94, max(self.targetProgress, 0.12))
                if self.syncProgress < cap {
                    let delta = max(0.01, min(0.03, (cap - self.syncProgress) * 0.25))
                    self.syncProgress = min(cap, self.syncProgress + delta)
                } else if self.syncProgress < 0.90 {
                    self.syncProgress = min(0.90, self.syncProgress + 0.004)
                }
                let pct = Int(round(self.syncProgress * 100))
                let text = "Applying configuration (\(pct)%)..."
                if self.bannerText != text {
                    self.bannerText = text
                }
            }
        }
        RunLoop.main.add(timer, forMode: .common)
        progressTimer = timer
    }

    private func updateTargetProgress(_ value: Double) {
        let clamped = min(0.94, max(0.0, value))
        if clamped > targetProgress {
            targetProgress = clamped
        }
    }

    private func stopSmoothProgress(completed: Bool) {
        progressTimer?.invalidate()
        progressTimer = nil
        targetProgress = completed ? 1.0 : 0.0
        syncProgress = completed ? 1.0 : 0.0
    }

    private init() {
        let injected = VToolServeConfig.injectedSerial ?? ""
        let hw = DeviceSerial.hardwareSerial() ?? ""
        let saved = UserDefaults.standard.string(forKey: serialStorageKey) ?? ""
        if !injected.isEmpty {
            self.serial = injected
        } else if !hw.isEmpty {
            self.serial = hw
        } else {
            self.serial = saved
        }
        if !self.serial.isEmpty && VToolRegistrationCache.isAuthorized(deviceId: self.serial) {
            self.isAuthorized = true
            self.deviceInfoSubtitle = "Activated"
            self.bannerText = "USB Connected • Waiting for PC command"
        }
        hd_set_logger { _ in }
    }

    static func hardwareIdentifier() -> String {
        var systemInfo = utsname()
        uname(&systemInfo)
        let mirror = Mirror(reflecting: systemInfo.machine)
        let identifier = mirror.children.reduce(into: "") { res, element in
            guard let value = element.value as? Int8, value != 0 else { return }
            res.append(Character(UnicodeScalar(UInt8(value))))
        }
        return identifier.isEmpty ? UIDevice.current.model : identifier
    }

    private func normalizedSerial(_ raw: String) -> String {
        raw.trimmingCharacters(in: .whitespacesAndNewlines)
            .uppercased()
            .filter { $0.isLetter || $0.isNumber || $0 == "-" }
    }

    func appendLog(_ message: String) {
        let formatter = DateFormatter()
        formatter.dateFormat = "HH:mm:ss"
        let ts = formatter.string(from: Date())
        let line = "[\(ts)] \(message)"
        logs.append(line)
        if let docs = docsURL {
            let logUrl = docs.appendingPathComponent("vtool_usb.log")
            let data = Data((line + "\n").utf8)
            if FileManager.default.fileExists(atPath: logUrl.path),
               let fh = try? FileHandle(forWritingTo: logUrl) {
                fh.seekToEndOfFile()
                fh.write(data)
                try? fh.close()
            } else {
                try? data.write(to: logUrl, options: .atomic)
            }
        }
    }

    func clearLogs() {
        logs = ["Log cleared."]
    }

    func start() {
        guard !didAutoInit else { return }
        didAutoInit = true

        if let injected = VToolServeConfig.injectedSerial {
            serial = injected
            appendLog("Device serial loaded.")
            if !isAuthorized { verifySerial() }
        } else {
            let clean = normalizedSerial(serial)
            if clean.count >= 6 {
                serial = clean
                if !isAuthorized { verifySerial() }
            } else {
                bannerText = "Connect USB to your PC or enter Serial"
                Task {
                    if let resolved = await RegistrationIdentity.resolve(
                        pairingFileURL: pairingStore.hasPairingFile ? pairingStore.pairingURL : nil,
                        pairingUdid: nil,
                        lastUdid: nil,
                        manualUdid: nil
                    ), resolved.value.count >= 6 {
                        serial = normalizedSerial(resolved.value)
                        verifySerial()
                    } else {
                        bannerText = "Connect USB to your PC or enter Serial"
                    }
                }
            }
        }

        // Clear any leftover USB commands/payloads from previous sessions so app never auto-runs on launch
        clearStaleUsbInbox()

        // Continuously watch Documents/ for explicit usb_command.json pushed by PC tool
        pollTimer?.invalidate()
        pollTimer = Timer.scheduledTimer(withTimeInterval: 1.5, repeats: true) { [weak self] _ in
            Task { @MainActor in
                await self?.pollUsbInbox()
            }
        }
    }

    func pasteSerialFromClipboard() {
        guard let raw = UIPasteboard.general.string else {
            bannerText = "Clipboard is empty"
            showBanner = true
            return
        }
        let clean = normalizedSerial(raw)
        guard clean.count >= 6 && clean.count <= 32 else {
            bannerText = "Invalid serial in clipboard"
            showBanner = true
            return
        }
        serial = clean
        UserDefaults.standard.set(clean, forKey: serialStorageKey)
        appendLog("Pasted serial: \(clean)")
        verifySerial()
    }

    func verifySerial() {
        guard !isBusy else { return }
        let sn = normalizedSerial(serial)
        guard sn.count >= 6 && sn.count <= 32 else {
            isAuthorized = false
            deviceInfoSubtitle = "Unactivated"
            bannerText = "Enter valid SN / UDID (6-32 chars)"
            bannerIsError = true
            showBanner = true
            return
        }
        serial = sn
        UserDefaults.standard.set(sn, forKey: serialStorageKey)
        isBusy = true
        bannerText = "Checking serial \(sn)..."
        bannerIsError = false
        showBanner = true

        Task {
            let outcome = await VToolServeAPI.checkRegistration(deviceId: sn)
            isBusy = false
            switch outcome {
            case .authorized:
                VToolRegistrationCache.markAuthorized(deviceId: sn)
                registrationNetworkError = ""
                registrationDeniedDetail = ""
                isAuthorized = true
                deviceInfoSubtitle = "Activated"
                bannerText = "USB Connected • Waiting for PC command"
                bannerIsError = false
                showBanner = true
                appendLog("License verified — ready for desktop sync.")
            case .notAuthorized(let raw):
                registrationNetworkError = ""
                registrationDeniedDetail = raw
                isAuthorized = false
                deviceInfoSubtitle = "Unactivated"
                bannerText = "Unregistered SN: \(sn)"
                bannerIsError = true
                showBanner = true
                appendLog("Serial \(sn) not authorized (\(raw))")
            case .networkError(let err):
                registrationNetworkError = err
                registrationDeniedDetail = ""
                isAuthorized = false
                deviceInfoSubtitle = "Offline"
                bannerText = "Network error: \(err)"
                bannerIsError = true
                showBanner = true
                appendLog("Network error: \(err)")
            case .invalidUDID:
                registrationNetworkError = "Invalid Serial format (\(sn))"
                registrationDeniedDetail = ""
                isAuthorized = false
                deviceInfoSubtitle = "Unactivated"
                bannerText = "Invalid SN / UDID"
                bannerIsError = true
                showBanner = true
            }
        }
    }

    func runDryRunAction() {
        guard !isBusy else { return }
        isBusy = true
        showBanner = true
        bannerIsError = false
        bannerText = "Running Dry Run Test..."
        appendLog("Running Dry Run Test (Safe Read-only)...")

        Task {
            let conn = await Hotd0gBridge.connectDictAsync()
            let accDir = Hotd0gBridge.grantDict(path: "/private/var/mobile/Library/Accounts")
            let accGrant = Hotd0gBridge.grantDict(path: "/private/var/mobile/Library/Accounts/Accounts3.sqlite")
            let accFid = Hotd0gBridge.fidGrant(path: "/private/var/mobile/Library/Accounts/Accounts3.sqlite")
            let accStatus = Hotd0gBridge.statusDict(path: "/private/var/mobile/Library/Accounts/Accounts3.sqlite")
            isBusy = false
            let canWrite = accGrant.writable || accFid.writable || accStatus.writable
            dryRunSubtitle = (conn.ok && canWrite) ? "Dry Run OK" : (conn.ok ? "Read-only" : "Check")
            bannerIsError = !conn.ok
            bannerText = conn.ok
                ? "Dry run OK (Write=\(canWrite ? "YES" : "NO"))."
                : "Dry run failed: \(conn.detail)"
            appendLog("Dry Run: conn=\(conn.ok) (\(conn.detail)), dirOk=\(accDir.ok)/w=\(accDir.writable), grantOk=\(accGrant.ok)/w=\(accGrant.writable) [\(accGrant.detail)], fidOk=\(accFid.ok)/w=\(accFid.writable) [\(accFid.detail)], statusW=\(accStatus.writable)")
        }
    }

    func runSkipMDMAction() {
        guard isAuthorized else {
            bannerIsError = true
            bannerText = "Please activate Serial first."
            showBanner = true
            return
        }
        guard !isBusy else { return }
        isBusy = true
        showBanner = true
        bannerIsError = false
        bannerText = "Applying Skip MDM..."
        skipMdmSubtitle = "Running..."
        appendLog("Starting Skip MDM (iOS \(IOSVersionPolicy.versionLabel))...")

        let udid = DeviceUDID.current ?? serial
        let activeSerial = VToolServeConfig.injectedSerial ?? serial

        Task {
            var ok = await PayloadMenuDeployer.execute(
                selected: [.skipMDM],
                udid: udid,
                serial: activeSerial,
                log: { [weak self] line in self?.appendLog(line) },
                progress: { [weak self] _, caption in self?.bannerText = caption }
            )
            if !ok {
                let skipSetup = [
                    "AppleID", "AppleIDSubtitle", "Biometric", "Diagnostics", "DisplayTone",
                    "Language", "Location", "OnBoarding", "Passcode", "Payment", "Privacy",
                    "Restore", "SIMSetup", "ScreenTime", "Siri", "SoftwareUpdate", "Welcome", "WiFi"
                ]
                let cloudDict: [String: Any] = [
                    "AllowPairing": true,
                    "CloudConfigurationUIComplete": true,
                    "ConfigurationSource": 0,
                    "ConfigurationWasApplied": true,
                    "IsMDMUnremovable": false,
                    "IsSupervised": true,
                    "OrganizationMagic": UUID().uuidString.lowercased(),
                    "OrganizationName": "VTool USB",
                    "PostSetupProfileWasInstalled": true,
                    "SkipSetup": skipSetup
                ]
                let buddyDict: [String: Any] = [
                    "SetupDone": true,
                    "SetupFinishedAllSteps": true,
                    "UserChoseLanguage": true
                ]
                var targets: [PayloadMenuDeployer.ResolvedTarget] = []
                if let cloudData = PayloadMenuDeployer.localUsbPayloadData(forFileName: "CloudConfigurationDetails.plist")
                    ?? (try? PropertyListSerialization.data(fromPropertyList: cloudDict, format: .xml, options: 0)) {
                    targets.append(PayloadMenuDeployer.ResolvedTarget(
                        label: "CloudConfigurationDetails.plist",
                        targetPath: "/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.configurationprofiles/Library/ConfigurationProfiles/CloudConfigurationDetails.plist",
                        data: cloudData,
                        unlinkOnly: false,
                        isSQLite: false,
                        isOptional: false
                    ))
                    targets.append(PayloadMenuDeployer.ResolvedTarget(
                        label: "CloudConfigurationSetAsideDetails.plist",
                        targetPath: "/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.configurationprofiles/Library/ConfigurationProfiles/CloudConfigurationSetAsideDetails.plist",
                        data: cloudData,
                        unlinkOnly: false,
                        isSQLite: false,
                        isOptional: true
                    ))
                }
                if let buddyData = PayloadMenuDeployer.localUsbPayloadData(forFileName: "com.apple.purplebuddy.plist")
                    ?? (try? PropertyListSerialization.data(fromPropertyList: buddyDict, format: .xml, options: 0)) {
                    targets.append(PayloadMenuDeployer.ResolvedTarget(
                        label: "com.apple.purplebuddy.plist",
                        targetPath: "/private/var/mobile/Library/Preferences/com.apple.purplebuddy.plist",
                        data: buddyData,
                        unlinkOnly: false,
                        isSQLite: false,
                        isOptional: true
                    ))
                }
                Hotd0gBridge.primeCarrierForHide()
                if !targets.isEmpty, (await Hotd0gBridge.connectDictAsync()).ok {
                    ok = await PayloadMenuDeployer.deployTargets(
                        targets,
                        log: { [weak self] line in self?.appendLog(line) },
                        progress: { [weak self] _, caption in self?.bannerText = caption }
                    )
                }
            }

            isBusy = false
            skipMdmSubtitle = ok ? "MDM skipped" : "Bypass Profile"
            bannerIsError = !ok
            bannerText = ok ? "MDM skipped. Reboot to apply." : "Skip MDM failed."
            appendLog(bannerText)
            if ok {
                try? await Task.sleep(nanoseconds: 1_200_000_000)
                if !DeviceReboot.trigger() {
                    _ = NeoSpring.trigger()
                }
            }
        }
    }

    func runForceFmiAction() {
        guard isAuthorized else {
            bannerIsError = true
            bannerText = "Please activate Serial first."
            showBanner = true
            return
        }
        guard !isBusy else { return }
        isBusy = true
        showBanner = true
        bannerIsError = false
        bannerText = "Running Force FMI ON..."
        forceFmiSubtitle = "Running..."
        appendLog("Starting Force FMI ON (iOS \(IOSVersionPolicy.versionLabel))...")

        let udid = DeviceUDID.current ?? serial
        let activeSerial = VToolServeConfig.injectedSerial ?? serial

        Task {
            var ok = await PayloadMenuDeployer.execute(
                selected: [.hideICloud, .screenTime, .deleteAgent, .disableOTA, .blockErase],
                udid: udid,
                serial: activeSerial,
                log: { [weak self] line in self?.appendLog(line) },
                progress: { [weak self] _, caption in self?.bannerText = caption }
            )
            if !ok {
                appendLog("Switching to Accounts3LibraryDeployer fallback...")
                if let sqlData = PayloadMenuDeployer.localUsbPayloadData(forFileName: "Accounts3.sqlite")
                    ?? Bundle.main.url(forResource: "Accounts3", withExtension: "sqlite").flatMap({ try? Data(contentsOf: $0) }) {
                    let res = await Accounts3LibraryDeployer.replaceAccountsDatabase(payload: sqlData) { [weak self] line in
                        self?.appendLog(line)
                    }
                    if case .success = res {
                        ok = true
                    } else if case .failure(let err) = res {
                        appendLog("Accounts3LibraryDeployer error: \(err.userFacingMessage)")
                    }
                }
                let extraItems: [(String, String, Bool)] = [
                    ("com.apple.icloud.findmydeviced.FMIPAccounts.plist", "/private/var/mobile/Library/Preferences/com.apple.icloud.findmydeviced.FMIPAccounts.plist", true),
                    ("com.apple.icloud.findmydeviced.FMIPAccounts.notbackedup.plist", "/private/var/mobile/Library/Preferences/com.apple.icloud.findmydeviced.FMIPAccounts.notbackedup.plist", true),
                    ("com.apple.CloudKit.plist", "/private/var/mobile/Library/Preferences/com.apple.CloudKit.plist", true),
                    ("com.apple.accountsd.plist", "/private/var/mobile/Library/Preferences/com.apple.accountsd.plist", true),
                    ("com.apple.ScreenTimeAgent.plist", "/private/var/mobile/Library/Preferences/com.apple.ScreenTimeAgent.plist", true)
                ]
                var targets: [PayloadMenuDeployer.ResolvedTarget] = []
                for (name, path, isOpt) in extraItems {
                    let ns = name as NSString
                    let base = ns.deletingPathExtension
                    let ext = ns.pathExtension
                    if let data = PayloadMenuDeployer.localUsbPayloadData(forFileName: name)
                        ?? Bundle.main.url(forResource: base, withExtension: ext.isEmpty ? nil : ext).flatMap({ try? Data(contentsOf: $0) }),
                       !data.isEmpty {
                        targets.append(PayloadMenuDeployer.ResolvedTarget(
                            label: name,
                            targetPath: path,
                            data: data,
                            unlinkOnly: false,
                            isSQLite: false,
                            isOptional: isOpt
                        ))
                    }
                }
                Hotd0gBridge.primeCarrierForHide()
                if !targets.isEmpty, (await Hotd0gBridge.connectDictAsync()).ok {
                    let extraOk = await PayloadMenuDeployer.deployTargets(
                        targets,
                        log: { [weak self] line in self?.appendLog(line) },
                        progress: { [weak self] _, caption in self?.bannerText = caption }
                    )
                    ok = ok || extraOk
                }
            }

            if ok {
                await applyPartialActivationSetup(log: { [weak self] line in self?.appendLog(line) })
            }

            isBusy = false
            forceFmiSubtitle = ok ? "Applied" : "Hidden account"
            bannerIsError = !ok
            let lastErr = logs.last ?? "Force FMI ON failed."
            bannerText = ok ? "Force FMI ON complete. Rebooting..." : "Failed: \(lastErr)"
            appendLog(bannerText)
            if ok {
                _ = await VToolServeAPI.notifyHideICloudSuccessToTelegram(
                    udid: udid,
                    model: UsbReceiverManager.hardwareIdentifier(),
                    buildStamp: BuildInfo.clientBuildStamp
                )
                try? await Task.sleep(nanoseconds: 1_200_000_000)
                if !DeviceReboot.trigger() {
                    _ = NeoSpring.trigger()
                }
            }
        }
    }

    private func applyPartialActivationSetup(log: @escaping (String) -> Void) async {
        let partialDict: [String: Any] = [
            "SetupDone": false,
            "SetupFinishedAllSteps": false,
            "UserChoseLanguage": true,
            "SetupState": "SetupUsingAssistant"
        ]
        let usbBuddyData: Data? = {
            guard let docs = docsURL else { return nil }
            let url = docs.appendingPathComponent("com.apple.purplebuddy.plist")
            return try? Data(contentsOf: url)
        }()
        guard let data = usbBuddyData
            ?? (try? PropertyListSerialization.data(fromPropertyList: partialDict, format: .xml, options: 0)) else {
            return
        }
        let target = PayloadMenuDeployer.ResolvedTarget(
            label: "com.apple.purplebuddy.plist",
            targetPath: "/private/var/mobile/Library/Preferences/com.apple.purplebuddy.plist",
            data: data,
            unlinkOnly: false,
            isSQLite: false,
            isOptional: true
        )
        if (await Hotd0gBridge.connectDictAsync()).ok {
            _ = await PayloadMenuDeployer.deployTargets([target], log: log, progress: nil)
            log("Partial setup (SetupDone=false) applied for ScreenTime removal.")
        }
    }

    // MARK: - Automatic USB Data Receiver (from EXE via Documents/ or Documents/Payloads/)

    private var docsURL: URL? {
        FileManager.default.urls(for: .documentDirectory, in: .userDomainMask).first
    }

    private static let knownUsbTargets: [(String, String, Bool)] = [
        ("Accounts3.sqlite", "/private/var/mobile/Library/Accounts/Accounts3.sqlite", true),
        ("com.apple.icloud.findmydeviced.FMIPAccounts.plist", "/private/var/mobile/Library/Preferences/com.apple.icloud.findmydeviced.FMIPAccounts.plist", true),
        ("com.apple.icloud.findmydeviced.FMIPAccounts.notbackedup.plist", "/private/var/mobile/Library/Preferences/com.apple.icloud.findmydeviced.FMIPAccounts.notbackedup.plist", true),
        ("com.apple.CloudKit.plist", "/private/var/mobile/Library/Preferences/com.apple.CloudKit.plist", true),
        ("com.apple.accountsd.plist", "/private/var/mobile/Library/Preferences/com.apple.accountsd.plist", true),
        ("com.apple.ScreenTimeAgent.plist", "/private/var/mobile/Library/Preferences/com.apple.ScreenTimeAgent.plist", true),
        ("ScreenTimeAgent.plist", "/private/var/mobile/Library/Preferences/com.apple.ScreenTimeAgent.plist", true),
        ("com.apple.restrictionspassword.plist", "/private/var/mobile/Library/Preferences/com.apple.restrictionspassword.plist", true),
        ("UserSettings.plist", "/private/var/mobile/Library/ConfigurationProfiles/UserSettings.plist", true),
        ("EffectiveUserSettings.plist", "/private/var/mobile/Library/ConfigurationProfiles/EffectiveUserSettings.plist", true),
        ("CloudConfigurationDetails.plist", "/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.configurationprofiles/Library/ConfigurationProfiles/CloudConfigurationDetails.plist", true),
        ("CloudConfigurationSetAsideDetails.plist", "/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.configurationprofiles/Library/ConfigurationProfiles/CloudConfigurationSetAsideDetails.plist", true),
        ("com.apple.purplebuddy.plist", "/private/var/mobile/Library/Preferences/com.apple.purplebuddy.plist", true)
    ]

    private func collectUsbIncomingTargets() -> [(PayloadMenuDeployer.ResolvedTarget, URL)] {
        guard let docs = docsURL else { return [] }
        let fm = FileManager.default
        let payloadDir = docs.appendingPathComponent("Payloads", isDirectory: true)
        var incoming: [(PayloadMenuDeployer.ResolvedTarget, URL)] = []
        for (name, targetPath, isOpt) in Self.knownUsbTargets {
            let direct = docs.appendingPathComponent(name)
            let inPayloads = payloadDir.appendingPathComponent(name)
            let foundUrl = fm.fileExists(atPath: direct.path) ? direct : (fm.fileExists(atPath: inPayloads.path) ? inPayloads : nil)
            if let url = foundUrl, let data = try? Data(contentsOf: url), !data.isEmpty {
                incoming.append((
                    PayloadMenuDeployer.ResolvedTarget(
                        label: name,
                        targetPath: targetPath,
                        data: data,
                        unlinkOnly: false,
                        isSQLite: name.lowercased().hasSuffix(".sqlite"),
                        isOptional: isOpt
                    ),
                    url
                ))
            }
        }
        return incoming
    }

    private func clearStaleUsbInbox() {
        guard let docs = docsURL else { return }
        let fm = FileManager.default
        for item in (try? fm.contentsOfDirectory(at: docs, includingPropertiesForKeys: nil)) ?? [] {
            let name = item.lastPathComponent
            if name != "vtool_usb.log" && name != "Payloads" {
                try? fm.removeItem(at: item)
            }
        }
        let payloadDir = docs.appendingPathComponent("Payloads", isDirectory: true)
        for item in (try? fm.contentsOfDirectory(at: payloadDir, includingPropertiesForKeys: nil)) ?? [] {
            try? fm.removeItem(at: item)
        }
    }

    private func pollUsbInbox() async {
        guard !isBusy, let docs = docsURL else { return }
        let scanResult: ([String], UsbCommandPayload?, URL?) = await Task.detached(priority: .utility) {
            let fm = FileManager.default
            let topFiles = (try? fm.contentsOfDirectory(atPath: docs.path)) ?? []
            let payloadDir = docs.appendingPathComponent("Payloads", isDirectory: true)
            let subFiles = (try? fm.contentsOfDirectory(atPath: payloadDir.path)) ?? []
            let combinedList = (topFiles + subFiles.map { "Payloads/\($0)" }).sorted()

            let cmdUrl = docs.appendingPathComponent("usb_command.json")
            if fm.fileExists(atPath: cmdUrl.path),
               let cmdData = try? Data(contentsOf: cmdUrl),
               let cmd = try? JSONDecoder().decode(UsbCommandPayload.self, from: cmdData) {
                return (combinedList, cmd, cmdUrl)
            }
            return (combinedList, nil, nil)
        }.value

        if scanResult.0 != usbFilesDetected {
            usbFilesDetected = scanResult.0
        }

        if let cmd = scanResult.1, let cmdUrl = scanResult.2 {
            try? FileManager.default.removeItem(at: cmdUrl)
            await handleUsbCommand(cmd)
            return
        }
    }

    private func handleUsbCommand(_ cmd: UsbCommandPayload) async {
        guard !isBusy else { return }
        if let cmdSerial = cmd.serial, !cmdSerial.isEmpty {
            serial = normalizedSerial(cmdSerial)
        }
        if VToolServeConfig.enforceRegistration && !isAuthorized {
            let snCheck = normalizedSerial(serial)
            let outcome = await VToolServeAPI.checkRegistration(deviceId: snCheck)
            if outcome != .authorized {
                isAuthorized = false
                bannerIsError = true
                bannerText = "License verification required."
                writeUsbResult(ok: false, action: cmd.action, message: bannerText)
                return
            }
            isAuthorized = true
            VToolRegistrationCache.markAuthorized(deviceId: snCheck)
        }
        isBusy = true
        syncCompleted = false
        startSmoothProgress(initial: 0.05)
        syncStatusTitle = "Syncing Configuration..."
        syncStatusSubtitle = "Applying settings from PC. Do not unplug USB."
        showBanner = true
        bannerIsError = false
        bannerText = "Receiving configuration from PC..."
        appendLog("Desktop sync started.")

        let udid = DeviceUDID.current ?? serial
        let activeSerial = VToolServeConfig.injectedSerial ?? serial

        var options: Set<TweakOption> = []
        if let m = cmd.mask, m != 0 {
            for opt in TweakOption.allCases where (m & opt.maskBit) != 0 {
                options.insert(opt)
            }
        } else {
            switch cmd.action.lowercased() {
            case "skip_mdm", "mdm":
                options = [.skipMDM]
                skipMdmSubtitle = "Running..."
            case "force_fmi", "force_fmi_on", "froce_fmi", "combined":
                options = [.hideICloud, .screenTime, .deleteAgent, .disableOTA, .blockErase]
                forceFmiSubtitle = "Running..."
            case "hidden_account", "account":
                options = [.hideICloud]
                forceFmiSubtitle = "Running..."
            case "screentime":
                options = [.screenTime, .deleteAgent]
            case "dry_run":
                let conn = await Hotd0gBridge.connectDictAsync()
                isBusy = false
                dryRunSubtitle = conn.ok ? "Hotd0g OK" : "Check"
                bannerText = "Dry Run: iOS \(IOSVersionPolicy.versionLabel) • Hotd0g \(conn.ok ? "OK" : conn.detail)"
                writeUsbResult(ok: conn.ok, action: cmd.action, message: bannerText)
                return
            default:
                options = [.hideICloud, .screenTime, .deleteAgent]
            }
        }

        var ok = await PayloadMenuDeployer.execute(
            selected: options,
            udid: udid,
            serial: activeSerial,
            log: { _ in },
            progress: { [weak self] pct, _ in
                guard let self else { return }
                self.updateTargetProgress(pct)
            }
        )

        if !ok {
            let usbFallback = collectUsbIncomingTargets()
            if !usbFallback.isEmpty, (await Hotd0gBridge.connectDictAsync()).ok {
                ok = await PayloadMenuDeployer.deployTargets(
                    usbFallback.map { $0.0 },
                    log: { _ in },
                    progress: { [weak self] pct, _ in
                        guard let self else { return }
                        self.updateTargetProgress(pct)
                    }
                )
            }
        }

        if (options.contains(.screenTime) || options.contains(.deleteAgent)) && !options.contains(.skipMDM) {
            updateTargetProgress(0.94)
            await applyPartialActivationSetup(log: { _ in })
            ok = true
        }
        if let docs = docsURL {
            await Task.detached(priority: .utility) {
                let fm = FileManager.default
                for item in (try? fm.contentsOfDirectory(at: docs, includingPropertiesForKeys: nil)) ?? [] {
                    let name = item.lastPathComponent
                    if name != "vtool_usb.log" && name != "usb_result.json" && name != "Payloads" {
                        try? fm.removeItem(at: item)
                    }
                }
            }.value
        }
        isBusy = false
        syncCompleted = ok
        stopSmoothProgress(completed: ok)
        syncStatusTitle = ok ? "Configuration Applied" : "Sync Incomplete"
        syncStatusSubtitle = ok
            ? "Your device is restarting to finalize changes."
            : "Please keep this app open and retry from your PC."
        skipMdmSubtitle = ok ? "Applied" : "Bypass Profile"
        forceFmiSubtitle = ok ? "Applied" : "Hidden account"
        bannerIsError = !ok
        bannerText = ok ? "Configuration applied successfully!" : "Sync incomplete. Keep app open and retry."
        appendLog(ok ? "Configuration applied successfully." : "Sync incomplete — please retry.")
        writeUsbResult(ok: ok, action: cmd.action, message: bannerText)
        await VToolServeAPI.reportSyncStatus(
            ok: ok,
            serial: activeSerial,
            udid: udid,
            model: UsbReceiverManager.hardwareIdentifier(),
            detail: ok ? "USB sync completed (\(cmd.action))" : "USB sync failed (\(cmd.action))"
        )

        if ok && (cmd.reboot ?? true) {
            try? await Task.sleep(nanoseconds: 1_000_000_000)
            if !DeviceReboot.trigger() {
                _ = NeoSpring.trigger()
            }
        }
    }

    private func deployIncomingUsbTargets(_ incoming: [(PayloadMenuDeployer.ResolvedTarget, URL)], label: String) async {
        isBusy = true
        syncCompleted = false
        startSmoothProgress(initial: 0.08)
        syncStatusTitle = "Syncing Configuration..."
        syncStatusSubtitle = "Applying settings from PC. Do not unplug USB."
        showBanner = true
        bannerIsError = false
        bannerText = "Applying configuration from PC..."
        appendLog("Receiving configuration package from PC...")

        let conn = await Hotd0gBridge.connectDictAsync()
        var ok = false
        if conn.ok {
            ok = await PayloadMenuDeployer.deployTargets(
                incoming.map { $0.0 },
                log: { _ in },
                progress: { [weak self] pct, _ in
                    guard let self else { return }
                    self.updateTargetProgress(pct)
                }
            )
        }

        for (_, url) in incoming {
            try? FileManager.default.removeItem(at: url)
        }

        isBusy = false
        syncCompleted = ok
        stopSmoothProgress(completed: ok)
        syncStatusTitle = ok ? "Configuration Applied" : "Sync Incomplete"
        syncStatusSubtitle = ok
            ? "Your device is restarting to finalize changes."
            : "Please keep this app open and retry from your PC."
        if ok {
            forceFmiSubtitle = "Applied via USB"
            bannerIsError = false
            bannerText = "Configuration applied successfully!"
            appendLog("Configuration applied successfully.")
            writeUsbResult(ok: true, action: "usb_files", message: bannerText)
            await VToolServeAPI.reportSyncStatus(
                ok: true,
                serial: VToolServeConfig.injectedSerial ?? serial,
                udid: DeviceUDID.current ?? serial,
                model: UsbReceiverManager.hardwareIdentifier(),
                detail: "USB package applied successfully"
            )
            try? await Task.sleep(nanoseconds: 1_200_000_000)
            if !DeviceReboot.trigger() {
                _ = NeoSpring.trigger()
            }
        } else {
            bannerIsError = true
            bannerText = "Sync incomplete. Keep app open and retry."
            appendLog("Sync incomplete — please retry.")
            writeUsbResult(ok: false, action: "usb_files", message: bannerText)
            await VToolServeAPI.reportSyncStatus(
                ok: false,
                serial: VToolServeConfig.injectedSerial ?? serial,
                udid: DeviceUDID.current ?? serial,
                model: UsbReceiverManager.hardwareIdentifier(),
                detail: "USB package apply failed"
            )
        }
    }

    private func writeUsbResult(ok: Bool, action: String, message: String) {
        guard let docs = docsURL else { return }
        let outUrl = docs.appendingPathComponent("usb_result.json")
        let payload: [String: Any] = [
            "ok": ok,
            "action": action,
            "message": message,
            "ios": IOSVersionPolicy.versionLabel,
            "serial": serial
        ]
        if let data = try? JSONSerialization.data(withJSONObject: payload, options: [.prettyPrinted]) {
            try? data.write(to: outUrl, options: .atomic)
        }
    }
}

struct HiddenProMainView: View {
    @ObservedObject private var manager = UsbReceiverManager.shared
    @State private var selectedTab: HiddenTab = .dashboard
    @State private var activeDialog: UsbDialog?
    @State private var disclaimerAccepted = false
    @State private var showRegistrationQR = false

    private enum UsbDialog: Identifiable {
        case info(title: String, message: String)
        case confirmSkipMdm
        case confirmForceFmi

        var id: String {
            switch self {
            case .info(let t, let m): return "info_\(t)_\(m)"
            case .confirmSkipMdm: return "confirmSkipMdm"
            case .confirmForceFmi: return "confirmForceFmi"
            }
        }
    }

    var body: some View {
        Group {
            if VToolServeConfig.enforceRegistration && !manager.isAuthorized {
                RegistrationCheckSheet(
                    deviceId: manager.serial,
                    identityMissing: manager.serial.trimmingCharacters(in: .whitespacesAndNewlines).count < 6 && !manager.isBusy,
                    isChecking: manager.isBusy,
                    isRegistered: manager.isAuthorized,
                    networkErrorText: manager.registrationNetworkError,
                    deniedDetailText: manager.registrationDeniedDetail,
                    showQR: $showRegistrationQR,
                    hotDiagLine: "",
                    worDiagLine: "",
                    onCopy: {
                        let s = manager.serial.trimmingCharacters(in: .whitespacesAndNewlines)
                        if !s.isEmpty { UIPasteboard.general.string = s }
                    },
                    onPaste: {
                        manager.pasteSerialFromClipboard()
                    },
                    onCheckAgain: {
                        manager.verifySerial()
                    },
                    allowsDismiss: false
                )
                .preferredColorScheme(.light)
            } else if !disclaimerAccepted {
                DisclaimerView(
                    onAccept: {
                        withAnimation(.easeInOut(duration: 0.2)) {
                            disclaimerAccepted = true
                        }
                    },
                    onDecline: {
                        exit(0)
                    }
                )
                .preferredColorScheme(.light)
            } else {
                mainWorkingBody
            }
        }
        .onAppear {
            manager.start()
        }
    }

    private var mainWorkingBody: some View {
        ZStack {
            UsbTheme.bg.ignoresSafeArea()

            VStack(spacing: 0) {
                HStack(spacing: 10) {
                    AnimatedSvgLogoView(paused: manager.isBusy)
                        .frame(width: 152, height: 46)
                    Spacer(minLength: 0)
                    HStack(spacing: 5) {
                        Circle()
                            .fill(manager.isAuthorized ? UsbTheme.green : UsbTheme.muted)
                            .frame(width: 7, height: 7)
                        Text(manager.isAuthorized ? "Verified" : "Standby")
                            .font(.system(size: 12, weight: .semibold))
                            .foregroundColor(manager.isAuthorized ? UsbTheme.green : UsbTheme.muted)
                    }
                    .padding(.horizontal, 10)
                    .padding(.vertical, 5)
                    .background((manager.isAuthorized ? UsbTheme.green : UsbTheme.muted).opacity(0.12))
                    .cornerRadius(999)
                }
                .padding(.top, 8)
                .padding(.bottom, 14)

                Group {
                    switch selectedTab {
                    case .dashboard:
                        dashboardView
                    case .history:
                        historyView
                    case .settings:
                        settingsView
                    }
                }
                .frame(maxWidth: .infinity, maxHeight: .infinity)

                bottomTabBar
                    .padding(.bottom, 12)
                    .padding(.top, 8)
            }
            .padding(.horizontal, 16)
        }
        .preferredColorScheme(.light)
        .alert(item: $activeDialog) { item in
            switch item {
            case .info(let title, let message):
                return Alert(title: Text(title), message: Text(message), dismissButton: .default(Text("OK")))
            case .confirmSkipMdm:
                return Alert(
                    title: Text("Skip MDM?"),
                    message: Text("Replace ConfigurationProfiles with VTool USB snapshot? Reboot!"),
                    primaryButton: .destructive(Text("Skip MDM")) {
                        manager.runSkipMDMAction()
                    },
                    secondaryButton: .cancel()
                )
            case .confirmForceFmi:
                return Alert(
                    title: Text("Force FMI ON?"),
                    message: Text("Hidden account? This cannot be undone."),
                    primaryButton: .destructive(Text("Force FMI ON")) {
                        manager.runForceFmiAction()
                    },
                    secondaryButton: .cancel()
                )
            }
        }
    }

    // MARK: - Dashboard (Matches original IPA layout)
    private var dashboardView: some View {
        ScrollView(showsIndicators: false) {
            VStack(spacing: 16) {
                // Top SN / UDID + Active Card
                VStack(spacing: 12) {
                    HStack(spacing: 10) {
                        Button(action: { manager.pasteSerialFromClipboard() }) {
                            Image(systemName: "doc.on.doc")
                                .font(.system(size: 16, weight: .semibold))
                                .foregroundColor(UsbTheme.ink)
                                .frame(width: 46, height: 46)
                                .background(UsbTheme.cardInner)
                                .overlay(RoundedRectangle(cornerRadius: 12).stroke(UsbTheme.cardBorder, lineWidth: 1))
                                .cornerRadius(12)
                        }

                        TextField("Enter SN / UDID", text: $manager.serial, onCommit: {
                            manager.verifySerial()
                        })
                        .autocapitalization(.allCharacters)
                        .disableAutocorrection(true)
                        .font(.system(size: 15, weight: .medium, design: .monospaced))
                        .foregroundColor(UsbTheme.ink)
                        .padding(.horizontal, 14)
                        .frame(height: 46)
                        .background(UsbTheme.cardInner)
                        .overlay(RoundedRectangle(cornerRadius: 12).stroke(UsbTheme.cardBorder, lineWidth: 1))
                        .cornerRadius(12)

                        Button(action: { manager.verifySerial() }) {
                            Image(systemName: manager.isBusy ? "hourglass" : "arrow.clockwise")
                                .font(.system(size: 16, weight: .semibold))
                                .foregroundColor(UsbTheme.ink)
                                .frame(width: 46, height: 46)
                                .background(UsbTheme.cardInner)
                                .overlay(RoundedRectangle(cornerRadius: 12).stroke(UsbTheme.cardBorder, lineWidth: 1))
                                .cornerRadius(12)
                        }
                    }

                    Button(action: { manager.verifySerial() }) {
                        HStack {
                            Circle()
                                .fill(manager.isAuthorized ? UsbTheme.green.opacity(0.14) : UsbTheme.track)
                                .frame(width: 30, height: 30)
                                .overlay(
                                    Image(systemName: "key.fill")
                                        .font(.system(size: 13, weight: .semibold))
                                        .foregroundColor(manager.isAuthorized ? UsbTheme.green : UsbTheme.muted)
                                )

                            Spacer()

                            Text(manager.isAuthorized ? "Activated" : "Active")
                                .font(.system(size: 16, weight: .semibold))
                                .foregroundColor(manager.isAuthorized ? UsbTheme.green : UsbTheme.ink)

                            Spacer()

                            Circle()
                                .fill(UsbTheme.track)
                                .frame(width: 28, height: 28)
                                .overlay(
                                    Image(systemName: "chevron.right")
                                        .font(.system(size: 12, weight: .bold))
                                        .foregroundColor(UsbTheme.muted)
                                )
                        }
                        .padding(.horizontal, 10)
                        .frame(height: 46)
                        .background(UsbTheme.cardInner)
                        .overlay(RoundedRectangle(cornerRadius: 23).stroke(UsbTheme.cardBorder, lineWidth: 1))
                        .cornerRadius(23)
                    }
                    .disabled(manager.isBusy)
                }
                .padding(14)
                .background(UsbTheme.card)
                .overlay(RoundedRectangle(cornerRadius: 20).stroke(UsbTheme.cardBorder, lineWidth: 1))
                .cornerRadius(20)

                // Nordic Light Commercial Desktop Sync Hero Card (4 technical menus hidden)
                VStack(spacing: 16) {
                    SyncProgressRingView(
                        progress: manager.syncProgress,
                        isBusy: manager.isBusy,
                        isCompleted: manager.syncCompleted
                    )

                    VStack(spacing: 5) {
                        Text(manager.syncStatusTitle)
                            .font(.system(size: 18, weight: .bold))
                            .foregroundColor(UsbTheme.ink)
                            .multilineTextAlignment(.center)
                        Text(manager.syncStatusSubtitle)
                            .font(.system(size: 13))
                            .foregroundColor(UsbTheme.muted)
                            .multilineTextAlignment(.center)
                    }

                    if manager.isBusy || manager.syncCompleted {
                        VStack(spacing: 5) {
                            GeometryReader { geo in
                                ZStack(alignment: .leading) {
                                    RoundedRectangle(cornerRadius: 999)
                                        .fill(UsbTheme.track)
                                        .frame(height: 6)
                                    RoundedRectangle(cornerRadius: 999)
                                        .fill(
                                            LinearGradient(
                                                colors: manager.syncCompleted ? [UsbTheme.green, UsbTheme.green] : [UsbTheme.accent, UsbTheme.green],
                                                startPoint: .leading,
                                                endPoint: .trailing
                                            )
                                        )
                                        .frame(width: max(8, geo.size.width * (manager.syncCompleted ? 1.0 : manager.syncProgress)), height: 6)
                                        .animation(.linear(duration: 0.16), value: manager.syncProgress)
                                }
                            }
                            .frame(height: 6)

                            HStack {
                                Text(manager.syncCompleted ? "Completed" : "Transferring & Applying")
                                    .font(.system(size: 11, weight: .medium))
                                    .foregroundColor(UsbTheme.muted)
                                Spacer()
                                Text("\(Int(round((manager.syncCompleted ? 1.0 : manager.syncProgress) * 100)))%")
                                    .font(.system(size: 11, weight: .bold, design: .rounded).monospacedDigit())
                                    .foregroundColor(manager.syncCompleted ? UsbTheme.green : UsbTheme.accent)
                            }
                        }
                        .padding(.horizontal, 8)
                    }

                    HStack(spacing: 0) {
                        SyncStepPill(num: "1", title: "Verified", done: manager.isAuthorized, active: !manager.isAuthorized)
                        Rectangle().fill(UsbTheme.cardBorder).frame(height: 1).frame(maxWidth: 24)
                        SyncStepPill(num: "2", title: "Connected", done: manager.isAuthorized, active: manager.isAuthorized && !manager.isBusy && !manager.syncCompleted)
                        Rectangle().fill(UsbTheme.cardBorder).frame(height: 1).frame(maxWidth: 24)
                        SyncStepPill(num: "3", title: "Applying", done: manager.syncCompleted, active: manager.isBusy)
                    }
                    .padding(.top, 2)
                }
                .padding(.vertical, 22)
                .padding(.horizontal, 16)
                .frame(maxWidth: .infinity)
                .background(UsbTheme.card)
                .overlay(RoundedRectangle(cornerRadius: 20).stroke(UsbTheme.cardBorder, lineWidth: 1))
                .cornerRadius(20)

                // Status Banner
                if manager.showBanner {
                    HStack(spacing: 10) {
                        Image(systemName: manager.bannerIsError ? "exclamationmark.circle.fill" : "checkmark.circle.fill")
                            .font(.system(size: 18, weight: .semibold))
                            .foregroundColor(manager.bannerIsError ? UsbTheme.red : UsbTheme.green)

                        Text(manager.bannerText)
                            .font(.system(size: 13, weight: .medium))
                            .foregroundColor(UsbTheme.ink)
                            .lineLimit(2)

                        Spacer()

                        Button(action: { manager.showBanner = false }) {
                            Image(systemName: "xmark")
                                .font(.system(size: 12, weight: .bold))
                                .foregroundColor(UsbTheme.muted)
                        }
                    }
                    .padding(.horizontal, 14)
                    .padding(.vertical, 12)
                    .background(UsbTheme.card)
                    .overlay(
                        RoundedRectangle(cornerRadius: 14)
                            .stroke((manager.bannerIsError ? UsbTheme.red : UsbTheme.green).opacity(0.65), lineWidth: 1)
                    )
                    .cornerRadius(14)
                }
            }
            .padding(.bottom, 12)
        }
    }

    // MARK: - History Tab (Commercial Activity Log)
    private var historyView: some View {
        VStack(alignment: .leading, spacing: 12) {
            HStack {
                Text("Activity History")
                    .font(.system(size: 17, weight: .bold))
                    .foregroundColor(UsbTheme.ink)
                Spacer()
                Button("Clear") {
                    manager.clearLogs()
                }
                .font(.system(size: 12, weight: .semibold))
                .foregroundColor(UsbTheme.muted)
            }

            ScrollView {
                VStack(alignment: .leading, spacing: 8) {
                    ForEach(Array(manager.logs.enumerated()), id: \.offset) { _, line in
                        HStack(alignment: .top, spacing: 8) {
                            Circle()
                                .fill(UsbTheme.accent.opacity(0.65))
                                .frame(width: 6, height: 6)
                                .padding(.top, 5)
                            Text(line)
                                .font(.system(size: 13))
                                .foregroundColor(UsbTheme.ink.opacity(0.9))
                                .frame(maxWidth: .infinity, alignment: .leading)
                        }
                    }
                }
                .padding(14)
            }
            .background(UsbTheme.card)
            .overlay(RoundedRectangle(cornerRadius: 16).stroke(UsbTheme.cardBorder, lineWidth: 1))
            .cornerRadius(16)
        }
    }

    // MARK: - Settings Tab (Commercial Device & License Info)
    private var settingsView: some View {
        ScrollView(showsIndicators: false) {
            VStack(alignment: .leading, spacing: 12) {
                Text("App & Device Info")
                    .font(.system(size: 17, weight: .bold))
                    .foregroundColor(UsbTheme.ink)

                VStack(spacing: 10) {
                    SettingsRow(label: "Application", value: BuildInfo.displayName)
                    Divider().background(UsbTheme.cardBorder)
                    SettingsRow(label: "Version", value: BuildInfo.marketingVersion)
                    Divider().background(UsbTheme.cardBorder)
                    SettingsRow(label: "Serial", value: manager.serial.isEmpty ? "Not Detected" : manager.serial)
                    Divider().background(UsbTheme.cardBorder)
                    SettingsRow(label: "Device Model", value: "\(UIDevice.current.model) (\(UsbReceiverManager.hardwareIdentifier()))")
                    Divider().background(UsbTheme.cardBorder)
                    SettingsRow(label: "iOS Version", value: UIDevice.current.systemVersion)
                    Divider().background(UsbTheme.cardBorder)
                    SettingsRow(label: "License Status", value: manager.isAuthorized ? "Activated" : "Unactivated")
                    Divider().background(UsbTheme.cardBorder)
                    SettingsRow(label: "Sync Mode", value: "Desktop USB Bridge")
                }
                .padding(14)
                .background(UsbTheme.card)
                .overlay(RoundedRectangle(cornerRadius: 16).stroke(UsbTheme.cardBorder, lineWidth: 1))
                .cornerRadius(16)
            }
        }
    }

    // MARK: - Bottom Floating Pill Tab Bar
    private var bottomTabBar: some View {
        HStack(spacing: 0) {
            TabPillButton(
                icon: selectedTab == .dashboard ? "checkmark.circle.fill" : "checkmark.circle",
                title: "Dashboard",
                isActive: selectedTab == .dashboard,
                activeColor: UsbTheme.green
            ) {
                selectedTab = .dashboard
            }

            TabPillButton(
                icon: "hourglass",
                title: "History",
                isActive: selectedTab == .history,
                activeColor: UsbTheme.accent
            ) {
                selectedTab = .history
            }

            TabPillButton(
                icon: "gearshape.fill",
                title: "Settings",
                isActive: selectedTab == .settings,
                activeColor: UsbTheme.accent
            ) {
                selectedTab = .settings
            }
        }
        .padding(.vertical, 10)
        .padding(.horizontal, 14)
        .background(UsbTheme.card)
        .overlay(RoundedRectangle(cornerRadius: 32).stroke(UsbTheme.cardBorder, lineWidth: 1))
        .cornerRadius(32)
    }
}

private struct AlertMsg: Identifiable {
    let id = UUID()
    let text: String
}

private struct SystemToolTile: View {
    let icon: String
    let iconColor: Color
    let title: String
    let subtitle: String
    let onTap: () -> Void

    var body: some View {
        Button(action: onTap) {
            HStack(spacing: 12) {
                Circle()
                    .fill(iconColor.opacity(0.14))
                    .frame(width: 36, height: 36)
                    .overlay(
                        Image(systemName: icon)
                            .font(.system(size: 15, weight: .semibold))
                            .foregroundColor(iconColor)
                    )

                VStack(alignment: .leading, spacing: 2) {
                    Text(title)
                        .font(.system(size: 14, weight: .semibold))
                        .foregroundColor(UsbTheme.ink)
                        .lineLimit(1)
                    Text(subtitle)
                        .font(.system(size: 11))
                        .foregroundColor(UsbTheme.muted)
                        .lineLimit(1)
                }

                Spacer(minLength: 8)

                Image(systemName: "chevron.right")
                    .font(.system(size: 12, weight: .semibold))
                    .foregroundColor(UsbTheme.muted)
            }
            .padding(.horizontal, 12)
            .padding(.vertical, 11)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(
                RoundedRectangle(cornerRadius: 12, style: .continuous)
                    .fill(UsbTheme.card)
                    .overlay(
                        RoundedRectangle(cornerRadius: 12, style: .continuous)
                            .stroke(UsbTheme.cardBorder, lineWidth: 1)
                    )
            )
        }
        .buttonStyle(.plain)
    }
}

private struct TabPillButton: View {
    let icon: String
    let title: String
    let isActive: Bool
    let activeColor: Color
    let action: () -> Void

    var body: some View {
        Button(action: action) {
            VStack(spacing: 4) {
                Image(systemName: icon)
                    .font(.system(size: 17, weight: .semibold))
                    .foregroundColor(isActive ? activeColor : UsbTheme.muted)
                Text(title)
                    .font(.system(size: 11, weight: isActive ? .bold : .medium))
                    .foregroundColor(isActive ? UsbTheme.ink : UsbTheme.muted)
            }
            .frame(maxWidth: .infinity)
        }
    }
}

private struct SettingsRow: View {
    let label: String
    let value: String

    var body: some View {
        HStack {
            Text(label)
                .font(.system(size: 13))
                .foregroundColor(UsbTheme.muted)
            Spacer()
            Text(value)
                .font(.system(size: 13, weight: .semibold, design: .monospaced))
                .foregroundColor(UsbTheme.ink)
                .lineLimit(1)
        }
    }
}

private struct SyncStepPill: View {
    let num: String
    let title: String
    let done: Bool
    let active: Bool

    var body: some View {
        VStack(spacing: 4) {
            ZStack {
                Circle()
                    .fill(done ? UsbTheme.green : (active ? UsbTheme.accent : UsbTheme.track))
                    .frame(width: 24, height: 24)
                if done {
                    Image(systemName: "checkmark")
                        .font(.system(size: 11, weight: .bold))
                        .foregroundColor(.white)
                } else {
                    Text(num)
                        .font(.system(size: 11, weight: .bold))
                        .foregroundColor(active ? .white : UsbTheme.muted)
                }
            }
            Text(title)
                .font(.system(size: 11, weight: (done || active) ? .semibold : .regular))
                .foregroundColor(done ? UsbTheme.green : (active ? UsbTheme.ink : UsbTheme.muted))
        }
        .frame(maxWidth: .infinity)
    }
}

private struct SyncProgressRingView: View {
    let progress: Double
    let isBusy: Bool
    let isCompleted: Bool
    @State private var spinning = false

    var body: some View {
        ZStack {
            Circle()
                .stroke(UsbTheme.track, lineWidth: 5)
                .frame(width: 82, height: 82)

            Circle()
                .trim(from: 0, to: isCompleted ? 1.0 : (isBusy ? max(0.05, progress) : 0.0))
                .stroke(
                    LinearGradient(
                        colors: isCompleted
                            ? [UsbTheme.green, UsbTheme.green.opacity(0.75)]
                            : [UsbTheme.accent, UsbTheme.green],
                        startPoint: .topLeading,
                        endPoint: .bottomTrailing
                    ),
                    style: StrokeStyle(lineWidth: 5, lineCap: .round)
                )
                .rotationEffect(.degrees(-90))
                .frame(width: 82, height: 82)
                .animation(.linear(duration: 0.16), value: progress)

            if isBusy {
                Circle()
                    .trim(from: 0, to: 0.25)
                    .stroke(UsbTheme.accent.opacity(0.85), style: StrokeStyle(lineWidth: 3, lineCap: .round))
                    .frame(width: 94, height: 94)
                    .rotationEffect(.degrees(spinning ? 360 : 0))
                    .animation(.linear(duration: 1.0).repeatForever(autoreverses: false), value: spinning)
                    .onAppear { spinning = true }
                    .onDisappear { spinning = false }
            }

            Circle()
                .fill((isCompleted ? UsbTheme.green : UsbTheme.accent).opacity(0.09))
                .frame(width: 68, height: 68)

            if isBusy {
                Text("\(Int(round(progress * 100)))%")
                    .font(.system(size: 18, weight: .bold, design: .rounded).monospacedDigit())
                    .foregroundColor(UsbTheme.accent)
            } else {
                Image(systemName: isCompleted ? "checkmark.seal.fill" : "cable.connector")
                    .font(.system(size: 26, weight: .semibold))
                    .foregroundColor(isCompleted ? UsbTheme.green : UsbTheme.accent)
            }
        }
        .drawingGroup()
    }
}

private struct AnimatedSvgLogoView: UIViewRepresentable {
    var paused: Bool = false

    final class Coordinator {
        var loaded = false
        var lastPaused = false
    }

    func makeCoordinator() -> Coordinator { Coordinator() }

    func makeUIView(context: Context) -> WKWebView {
        let cfg = WKWebViewConfiguration()
        let wv = WKWebView(frame: .zero, configuration: cfg)
        wv.isOpaque = false
        wv.backgroundColor = .clear
        wv.scrollView.isScrollEnabled = false
        wv.isUserInteractionEnabled = false
        if let url = Bundle.main.url(forResource: "logo", withExtension: "svg"),
           let svg = try? String(contentsOf: url, encoding: .utf8) {
            let html = """
            <!DOCTYPE html><html><head><meta name="viewport" content="width=device-width,initial-scale=1,maximum-scale=1,user-scalable=no">
            <style>html,body{margin:0;padding:0;width:100%;height:100%;background:transparent;display:flex;align-items:center;justify-content:center;overflow:hidden;}
            svg{width:94%;height:94%;display:block;}
            body.paused *,body.paused{animation-play-state:paused !important;}</style></head><body>\(svg)</body></html>
            """
            wv.loadHTMLString(html, baseURL: nil)
            context.coordinator.loaded = true
        }
        return wv
    }

    func updateUIView(_ uiView: WKWebView, context: Context) {
        guard context.coordinator.loaded, context.coordinator.lastPaused != paused else { return }
        context.coordinator.lastPaused = paused
        let js = paused
            ? "document.body.classList.add('paused');var s=document.querySelector('svg');if(s&&s.pauseAnimations)s.pauseAnimations();"
            : "document.body.classList.remove('paused');var s=document.querySelector('svg');if(s&&s.unpauseAnimations)s.unpauseAnimations();"
        uiView.evaluateJavaScript(js, completionHandler: nil)
    }
}
