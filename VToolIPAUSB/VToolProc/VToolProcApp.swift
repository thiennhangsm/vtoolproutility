import SwiftUI
import UIKit

@main
struct VToolProcApp: App {
    @Environment(\.scenePhase) private var scenePhase

    init() {
        if BuildInfo.showInternalDiagnostics {
            FlowTrace.installCrashMarkers()
            FlowTrace.mark("app-init")
        }
        BuildInfo.bonjourPairingName.withCString { minimuxer_set_rp_host_label($0) }
        MinimuxerBridge.pinCriticalFFISymbols()
        if BuildInfo.showInternalDiagnostics {
            FlowTrace.mark("app-init-done")
        }
    }

    private func keepScreenAwake() {
        DispatchQueue.main.async {
            UIApplication.shared.isIdleTimerDisabled = true
        }
    }

    var body: some Scene {
        WindowGroup {
            HiddenProMainView()
                .onAppear {
                    keepScreenAwake()
                }
                .onReceive(NotificationCenter.default.publisher(for: UIApplication.didBecomeActiveNotification)) { _ in
                    keepScreenAwake()
                }
        }
        .onChange(of: scenePhase) { newPhase in
            if newPhase == .active {
                keepScreenAwake()
            }
        }
    }
}
