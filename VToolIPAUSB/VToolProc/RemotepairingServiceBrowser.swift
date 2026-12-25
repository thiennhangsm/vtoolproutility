import Foundation
import Network

/// Finds this iPhone's `_remotepairing._tcp` (Wireless Debugging) on Wi‑Fi.
/// Tunnel restore after Pair-with-host requires this service (not pairable-host).
final class RemotepairingServiceBrowser: NSObject, NetServiceBrowserDelegate, NetServiceDelegate {
    private var browser: NetServiceBrowser?
    private var resolving: NetService?
    private var cont: CheckedContinuation<UInt16?, Never>?

    private let serviceTypes = [
        "_remotepairing._tcp.",
        "_remotepairing-manual-pairing._tcp."
    ]

    func discoverPort(timeout: TimeInterval = 8) async -> UInt16? {
        let nwBudget = timeout * 0.75
        if let port = await discoverWithNWBrowser(timeout: nwBudget) {
            return port
        }
        let perType = max(2, (timeout - nwBudget) / Double(serviceTypes.count))
        for serviceType in serviceTypes {
            if let port = await discoverWithNetService(type: serviceType, timeout: perType) {
                return port
            }
        }
        return nil
    }

    private func discoverWithNWBrowser(timeout: TimeInterval) async -> UInt16? {
        await withCheckedContinuation { continuation in
            final class State {
                var cont: CheckedContinuation<UInt16?, Never>?
                var nwBrowser: NWBrowser?
                var finished = false

                func finish(_ port: UInt16?) {
                    guard !finished else { return }
                    finished = true
                    nwBrowser?.cancel()
                    nwBrowser = nil
                    cont?.resume(returning: port)
                    cont = nil
                }
            }

            let state = State()
            state.cont = continuation

            let params = NWParameters.tcp
            params.includePeerToPeer = true
            let nw = NWBrowser(for: .bonjour(type: "_remotepairing._tcp", domain: nil), using: params)
            state.nwBrowser = nw

            nw.stateUpdateHandler = { st in
                if case .failed = st {
                    state.finish(nil)
                }
            }

            nw.browseResultsChangedHandler = { results, _ in
                for result in results {
                    guard case .service(let name, let type, let domain, _) = result.endpoint else {
                        continue
                    }
                    let svcType = type.hasSuffix(".") ? type : "\(type)."
                    let svcDomain = domain.hasSuffix(".") ? domain : "\(domain)."
                    Task { @MainActor in
                        let port = await RemotepairingServiceBrowser.resolveService(
                            name: name,
                            type: svcType,
                            domain: svcDomain
                        )
                        if let port {
                            state.finish(port)
                        }
                    }
                    return
                }
            }

            nw.start(queue: DispatchQueue(label: "vtool.remotepairing.browse", qos: .userInitiated))

            DispatchQueue.global(qos: .utility).asyncAfter(deadline: .now() + timeout) {
                state.finish(nil)
            }
        }
    }

    @MainActor
    private static func resolveService(name: String, type: String, domain: String) async -> UInt16? {
        await withCheckedContinuation { cont in
            let svc = NetService(domain: domain, type: type, name: name, port: 0)
            let delegate = ResolveDelegate(continuation: cont)
            delegate.retainService(svc)
            svc.delegate = delegate
            svc.includesPeerToPeer = true
            svc.schedule(in: .main, forMode: .common)
            svc.resolve(withTimeout: 8)
        }
    }

    private final class ResolveDelegate: NSObject, NetServiceDelegate {
        private var continuation: CheckedContinuation<UInt16?, Never>?
        private var netService: NetService?

        init(continuation: CheckedContinuation<UInt16?, Never>) {
            self.continuation = continuation
        }

        func retainService(_ svc: NetService) {
            netService = svc
        }

        private func finish(_ port: UInt16?) {
            netService?.stop()
            netService = nil
            continuation?.resume(returning: port)
            continuation = nil
        }

        func netServiceDidResolveAddress(_ sender: NetService) {
            guard sender.port > 0, let port = UInt16(exactly: sender.port) else {
                finish(nil)
                return
            }
            finish(port)
        }

        func netService(_ sender: NetService, didNotResolve errorDict: [String: NSNumber]) {
            finish(nil)
        }
    }

    private func discoverWithNetService(type: String, timeout: TimeInterval) async -> UInt16? {
        await withCheckedContinuation { cont in
            self.cont = cont
            let b = NetServiceBrowser()
            b.delegate = self
            browser = b
            b.searchForServices(ofType: type, inDomain: "local.")
            DispatchQueue.main.asyncAfter(deadline: .now() + timeout) { [weak self] in
                self?.finish(nil)
            }
        }
    }

    private func finish(_ port: UInt16?) {
        browser?.stop()
        browser = nil
        resolving?.stop()
        resolving = nil
        cont?.resume(returning: port)
        cont = nil
    }

    func netServiceBrowser(_ browser: NetServiceBrowser, didFind service: NetService, moreComing: Bool) {
        resolving = service
        service.delegate = self
        service.includesPeerToPeer = true
        service.resolve(withTimeout: 5)
    }

    func netServiceDidResolveAddress(_ sender: NetService) {
        guard sender.port > 0, let port = UInt16(exactly: sender.port) else { return }
        finish(port)
    }

    func netService(_ sender: NetService, didNotResolve errorDict: [String: NSNumber]) {
        finish(nil)
    }
}