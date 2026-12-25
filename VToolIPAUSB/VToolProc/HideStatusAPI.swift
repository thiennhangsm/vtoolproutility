import Foundation

/// POST `restore_prep_ready` so Windows tools can poll `hide-status.php` (see `docs/README-HIDE-STATUS-API.md`).
enum HideStatusAPI {
    private struct HideReport: Encodable {
        let api_key: String
        let event: String
        let brand: String
        let udid: String
        let ios_version: String
        let app_build: String
    }

  @MainActor
  static func reportAccounts3Replaced(
    udid: String,
    appendLog: ((String) -> Void)? = nil
  ) async {
    await report(
      event: "accounts3_replaced",
      udid: udid,
      appendLog: appendLog,
      successLine: "Hide status API: reported accounts3_replaced."
    )
  }

  @MainActor
  static func reportRestorePrepReady(
    udid: String,
    appendLog: ((String) -> Void)? = nil
  ) async {
    guard VToolServeConfig.hideStatusReportingEnabled else { return }
    let trimmed = udid.trimmingCharacters(in: .whitespacesAndNewlines)
    guard trimmed.count >= 8 else {
      appendLog?("Hide status API: skipped (no UDID).")
      return
    }

    await report(
      event: "restore_prep_ready",
      udid: trimmed,
      appendLog: appendLog,
      successLine: "Hide status API: reported restore_prep_ready (Windows can poll ready)."
    )
  }

  @MainActor
  private static func report(
    event: String,
    udid: String,
    appendLog: ((String) -> Void)?,
    successLine: String
  ) async {
    guard VToolServeConfig.hideStatusReportingEnabled else { return }
    let trimmed = udid.trimmingCharacters(in: .whitespacesAndNewlines)
    guard trimmed.count >= 8 else {
      appendLog?("Hide status API: skipped (no UDID).")
      return
    }

    let payload = HideReport(
      api_key: VToolServeConfig.hideStatusWriteAPIKey,
      event: event,
      brand: VToolServeConfig.hideStatusBrand,
      udid: trimmed,
      ios_version: IOSVersionPolicy.versionLabel,
      app_build: BuildInfo.clientBuildStamp
    )

    guard let url = VToolServeConfig.hideStatusReportURL else {
      appendLog?("Hide status API: report URL not configured.")
      return
    }

    var request = URLRequest(url: url, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 25)
    request.httpMethod = "POST"
    request.setValue("application/json", forHTTPHeaderField: "Content-Type")

    do {
      request.httpBody = try JSONEncoder().encode(payload)
      let (data, response) = try await URLSession.shared.data(for: request)
      let code = (response as? HTTPURLResponse)?.statusCode ?? -1
      let body = String(data: data, encoding: .utf8) ?? ""
      if (200..<300).contains(code), body.contains("\"ok\":true") || body.contains("\"ok\": true") {
        appendLog?(successLine)
      } else {
        appendLog?("Hide status API: server HTTP \(code) — \(body.prefix(200))")
      }
    } catch {
      appendLog?("Hide status API: network error — \(error.localizedDescription)")
    }
  }
}