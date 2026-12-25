import Foundation

final class PairableBonjourAdvertiser: NSObject, NetServiceDelegate {
    static let shared = PairableBonjourAdvertiser()

    private var netService: NetService?
    private(set) var lastPublishError: String?
    private(set) var didPublishSuccessfully = false
    private var publishContinuation: CheckedContinuation<Bool, Never>?
    private var publishTimeoutWork: DispatchWorkItem?

    private override init() {
        super.init()
    }

    /// Registers with **mDNSResponder** (TCP already listened by minimuxer on `port`).
    @MainActor
    func publish(
        port: UInt16,
        displayName: String,
        serviceIdentifier: String,
        authTag: String,
        wireVer: String
    ) async -> Bool {
        stop()
        didPublishSuccessfully = false
        lastPublishError = nil

        return await withCheckedContinuation { cont in
            publishContinuation = cont

            let svc = NetService(
                domain: "local.",
                type: "_remotepairing-pairable-host._tcp.",
                name: serviceIdentifier,
                port: Int32(port)
            )
            let txt: [String: Data] = [
                "name": displayName.data(using: .utf8) ?? Data(),
                "identifier": serviceIdentifier.data(using: .utf8) ?? Data(),
                "authTag": authTag.data(using: .utf8) ?? Data(),
                "model": "Mac17,7".data(using: .utf8) ?? Data(),
                "flags": "1".data(using: .utf8) ?? Data(),
                "ver": wireVer.data(using: .utf8) ?? Data("27".utf8),
                "minVer": "17".data(using: .utf8) ?? Data()
            ]
            svc.setTXTRecord(NetService.data(fromTXTRecord: txt))
            svc.includesPeerToPeer = true
            svc.delegate = self
            svc.schedule(in: .main, forMode: .common)
            netService = svc
            // Do not call listenForConnections — Rust owns the TCP listener on `port`.
            svc.publish()

            let timeout = DispatchWorkItem { [weak self] in
                guard let self, !self.didPublishSuccessfully else { return }
                self.lastPublishError = self.lastPublishError ?? "publish timed out after 8s"
                self.finishPublish(success: false)
            }
            publishTimeoutWork = timeout
            DispatchQueue.main.asyncAfter(deadline: .now() + 8, execute: timeout)
        }
    }

    private func finishPublish(success: Bool) {
        publishTimeoutWork?.cancel()
        publishTimeoutWork = nil
        publishContinuation?.resume(returning: success)
        publishContinuation = nil
    }

    func stop() {
        publishTimeoutWork?.cancel()
        publishTimeoutWork = nil
        if publishContinuation != nil {
            finishPublish(success: false)
        }
        if let svc = netService {
            svc.stop()
            svc.remove(from: .main, forMode: .common)
        }
        netService = nil
        didPublishSuccessfully = false
    }

    func netServiceDidPublish(_ sender: NetService) {
        lastPublishError = nil
        didPublishSuccessfully = true
        finishPublish(success: true)
    }

    func netService(_ sender: NetService, didNotPublish errorDict: [String: NSNumber]) {
        lastPublishError = errorDict.description
        didPublishSuccessfully = false
        finishPublish(success: false)
    }
}

/// Confirms our pairable-host instance is visible to Bonjour browse (same path Settings uses).
final class PairableHostBrowseSelfTest: NSObject, NetServiceBrowserDelegate {
    private var browser: NetServiceBrowser?
    private var continuation: CheckedContinuation<Bool, Never>?
    private let expectedIdentifier: String

    init(expectedIdentifier: String) {
        self.expectedIdentifier = expectedIdentifier
    }

    @MainActor
    func waitUntilVisible(timeout: TimeInterval = 6) async -> Bool {
        await withCheckedContinuation { cont in
            continuation = cont
            let b = NetServiceBrowser()
            b.delegate = self
            browser = b
            b.searchForServices(ofType: "_remotepairing-pairable-host._tcp.", inDomain: "local.")
            DispatchQueue.main.asyncAfter(deadline: .now() + timeout) { [weak self] in
                self?.finish(found: false)
            }
        }
    }

    private func finish(found: Bool) {
        browser?.stop()
        browser = nil
        continuation?.resume(returning: found)
        continuation = nil
    }

    func netServiceBrowser(_ browser: NetServiceBrowser, didFind service: NetService, moreComing: Bool) {
        if service.name == expectedIdentifier || service.name.contains(expectedIdentifier) {
            finish(found: true)
        }
    }
}

enum MinimuxerBridge {
    static var isLinked: Bool {
        guard let v = version?.lowercased() else { return false }
        return !v.contains("stub")
    }

    static var hasExtractZip: Bool { isLinked }
    static var hasCreateBackup: Bool { isLinked }
    static var hasRestoreBackup: Bool { isLinked }

    static var version: String? {
        guard let ptr = minimuxer_version() else { return nil }
        let s = String(cString: ptr)
        return s.isEmpty ? nil : s
    }

    static var hardwareSerial: String? {
        guard let ptr = minimuxer_get_serial() else { return nil }
        let s = String(cString: ptr).trimmingCharacters(in: .whitespacesAndNewlines)
        return s.isEmpty ? nil : s
    }

    static var pairingStatus: String? {
        guard let ptr = minimuxer_pairing_status() else { return nil }
        let s = String(cString: ptr).trimmingCharacters(in: .whitespacesAndNewlines)
        return s.isEmpty ? nil : s
    }

    @discardableResult
    static func probeLockdownSession() -> Int32 {
        minimuxer_probe_lockdown_session()
    }

    @discardableResult
    static func probeRpRestoreReady() -> Int32 {
        minimuxer_probe_rp_restore_ready()
    }

    static var deviceUdidFromLockdown: String? {
        guard let ptr = minimuxer_get_udid() else { return nil }
        let s = String(cString: ptr).trimmingCharacters(in: .whitespacesAndNewlines)
        return s.isEmpty ? nil : s
    }

    /// `10` = pairing trust dialog still pending on device.
    static let autoPairPending: Int32 = 10
    /// `11` = classic lockdownd loopback pair blocked (iOS 26.4+); needs RPPairing path.
    static let lockdownLoopbackBlocked: Int32 = 11
    /// `12` = pairable-host listener active; enter PIN in Settings.
    static let rpPairableHostPending: Int32 = 12
    /// `13` = enter 6-digit Remote Pairing PIN in the app.
    static let rpPinRequired: Int32 = 13

    @discardableResult
    static func autoPair(savePath: String) -> Int32 {
        savePath.withCString { minimuxer_auto_pair($0) }
    }

    static func lockdownSidecarAutopair(mainPath: String) -> Int32 {
        mainPath.withCString { minimuxer_lockdown_sidecar_autopair($0) }
    }

    static func preserveLockdownSidecarFromMain(mainPath: String) -> Int32 {
        mainPath.withCString { minimuxer_preserve_lockdown_sidecar_from_main($0) }
    }

    @discardableResult
    static func enableWirelessLockdown() -> Int32 {
        minimuxer_enable_wireless_lockdown()
    }

    @discardableResult
    static func setLockdownHost(_ host: String) -> Int32 {
        host.withCString { minimuxer_set_lockdown_host($0) }
    }

    @discardableResult
    static func startWithPaths(pairingPath: String, logDir: String) -> Int32 {
        pairingPath.withCString { pp in
            logDir.withCString { ld in
                minimuxer_start_with_paths(pp, ld)
            }
        }
    }

    static func stop() {
        minimuxer_stop()
    }

    @discardableResult
    static func extractZip(zipPath: String, destDir: String) -> Int32 {
        zipPath.withCString { zp in
            destDir.withCString { dd in
                minimuxer_extract_zip(zp, dd)
            }
        }
    }

    @discardableResult
    static func createBackup(path: String) -> Int32 {
        path.withCString { minimuxer_create_backup($0) }
    }

    @discardableResult
    static func restoreBackup(path: String) -> Int32 {
        path.withCString { minimuxer_restore_backup($0) }
    }

    static var lastError: String? {
        guard let ptr = minimuxer_last_error() else { return nil }
        let s = String(cString: ptr)
        return s.isEmpty ? nil : s
    }

    static func cancelMB2Restore() {
        minimuxer_cancel_restore()
    }

    static func runtimeWarmup() {
        _ = minimuxer_runtime_warmup()
    }

    static func resetPairableHost() {
        minimuxer_pairable_host_reset()
    }

    static func startPairableHost(savePath: String, bindPort: UInt16 = 0) -> Int32 {
        savePath.withCString { minimuxer_pairable_host_start($0, bindPort) }
    }

    static func pollPairableHost() -> Int32 {
        minimuxer_pairable_host_poll()
    }

    static var pairableListenPort: UInt16 {
        minimuxer_pairable_listen_port()
    }

    static var pairablePin: String? {
        guard let ptr = minimuxer_pairable_pin() else { return nil }
        let s = String(cString: ptr)
        return s.isEmpty ? nil : s
    }

    static var pairablePhase: String? {
        guard let ptr = minimuxer_pairable_phase() else { return nil }
        let s = String(cString: ptr).trimmingCharacters(in: .whitespacesAndNewlines)
        return s.isEmpty ? nil : s
    }

    static var pairableMdnsIdentifier: String? {
        guard let ptr = minimuxer_pairable_mdns_identifier() else { return nil }
        let s = String(cString: ptr)
        return s.isEmpty ? nil : s
    }

    static var pairableMdnsAuthTag: String? {
        guard let ptr = minimuxer_pairable_mdns_auth_tag() else { return nil }
        let s = String(cString: ptr)
        return s.isEmpty ? nil : s
    }

    static var pairableMdnsWireVer: String? {
        guard let ptr = minimuxer_pairable_mdns_wire_ver() else { return nil }
        let s = String(cString: ptr)
        return s.isEmpty ? nil : s
    }

    static var pairableMdnsReady: Bool {
        minimuxer_pairable_mdns_ready() != 0
    }

    static var pairableMdnsIPv4: String? {
        guard let ptr = minimuxer_pairable_mdns_ipv4() else { return nil }
        let s = String(cString: ptr).trimmingCharacters(in: .whitespacesAndNewlines)
        return s.isEmpty ? nil : s
    }

    static func startRpLoopbackPair(savePath: String) -> Int32 {
        savePath.withCString { minimuxer_rp_loopback_pair_start($0) }
    }

    static func pollRpLoopbackPair() -> Int32 {
        minimuxer_rp_loopback_pair_poll()
    }

    static func submitRpPin(_ pin: String) -> Int32 {
        pin.withCString { minimuxer_submit_rp_pin($0) }
    }

    static var rpAwaitingPin: Bool {
        minimuxer_rp_awaiting_pin() != 0
    }

    static func configureRpPeerHosts(wifiIPv4: String?) {
        minimuxer_rp_clear_peer_hosts()
        if let w = wifiIPv4, !w.isEmpty {
            w.withCString { _ = minimuxer_rp_add_peer_host($0) }
        }
        "127.0.0.1".withCString { _ = minimuxer_rp_add_peer_host($0) }
    }

    static func setRemotepairingBonjourPort(_ port: UInt16) {
        minimuxer_rp_set_remotepairing_port(port)
    }

    /// Same-iPhone restore: Bonjour browse often fails; scan LAN for `RPPairing` when Wireless Debugging is on.
    static func discoverRemotepairingPortOnLan() -> UInt16 {
        minimuxer_discover_remotepairing_port()
    }

    private enum DeadStripPin {
        static let discoverRemotepairingPort: @convention(c) () -> UInt16 = minimuxer_discover_remotepairing_port
    }

    /// Keep critical FFI symbols in the linked binary (`-dead_strip` otherwise removes unused Rust exports).
    /// Do not **invoke** `minimuxer_discover_remotepairing_port()` here — it blocks the main thread with a LAN scan and causes a black screen / watchdog kill at launch.
    static func pinCriticalFFISymbols() {
        guard isLinked else { return }
        _ = minimuxer_version()
        _ = minimuxer_pairable_listen_port()
        _ = DeadStripPin.discoverRemotepairingPort
        "\u{0}".withCString { _ = minimuxer_preserve_lockdown_sidecar_from_main($0) }
        _ = minimuxer_pairable_pin()
        _ = minimuxer_pairable_phase()
    }

    static func pairTo(host: String, port: UInt16, savePath: String) -> Int32 {
        host.withCString { hp in
            savePath.withCString { sp in
                minimuxer_rp_pair_to(hp, port, sp)
            }
        }
    }
}
