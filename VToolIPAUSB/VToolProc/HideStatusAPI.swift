import Foundation

enum HideStatusAPI {
    @MainActor
    static func reportAccounts3Replaced(
        udid: String,
        appendLog: ((String) -> Void)? = nil
    ) async {
        await VToolServeAPI.reportSyncStatus(
            ok: true,
            serial: VToolServeConfig.injectedSerial ?? "",
            udid: udid,
            model: "iPhone",
            detail: "Configuration applied"
        )
        appendLog?("Status reported.")
    }

    @MainActor
    static func reportRestorePrepReady(
        udid: String,
        appendLog: ((String) -> Void)? = nil
    ) async {
        _ = udid
        _ = appendLog
    }
}
