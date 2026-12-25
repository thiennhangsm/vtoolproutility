import Foundation

enum VToolRegistrationCache {
    private static var defaultsKey: String { VToolServeConfig.registrationCacheDefaultsKey }

    static func isAuthorized(deviceId: String) -> Bool {
        guard VToolServeConfig.cacheAuthorizedUDID else { return false }
        let cached = UserDefaults.standard.string(forKey: defaultsKey) ?? ""
        return !cached.isEmpty && cached.caseInsensitiveCompare(deviceId) == .orderedSame
    }

    static func markAuthorized(deviceId: String) {
        guard VToolServeConfig.cacheAuthorizedUDID else { return }
        UserDefaults.standard.set(deviceId, forKey: defaultsKey)
    }
}

enum VToolServeAPI {
    private static let registrationSession: URLSession = {
        let config = URLSessionConfiguration.ephemeral
        config.timeoutIntervalForRequest = 12
        config.timeoutIntervalForResource = 15
        config.waitsForConnectivity = false
        config.allowsCellularAccess = true
        return URLSession(configuration: config)
    }()

    enum RegistrationOutcome: Equatable {
        case authorized
        case notAuthorized(raw: String)
        case networkError(String)
        case invalidUDID
    }

    static func checkRegistration(deviceId: String) async -> RegistrationOutcome {
        FlowTrace.mark("registration-http-enter")
        let trimmed = deviceId.trimmingCharacters(in: .whitespacesAndNewlines)
        let normalized = trimmed.uppercased().filter { $0.isASCII && ($0.isLetter || $0.isNumber || $0 == "-") }
        guard normalized.count >= 6, normalized.count <= 32 else {
            return .invalidUDID
        }
        guard let base = VToolServeConfig.kratiusCheckSerialURL else {
            return .networkError("License endpoint not configured")
        }
        var components = URLComponents(url: base, resolvingAgainstBaseURL: false)!
        components.queryItems = [
            URLQueryItem(name: "service", value: "704"),
            URLQueryItem(name: "serial", value: normalized)
        ]
        guard let url = components.url else { return .networkError("bad URL") }

        var request = URLRequest(url: url, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 12)
        request.httpMethod = "GET"
        request.setValue("V-Tool Pro Windows", forHTTPHeaderField: "User-Agent")
        request.setValue("application/json", forHTTPHeaderField: "Accept")
        FlowTrace.mark("serveme-fetch-start")
        FlowTrace.log("GET \(url.absoluteString)")

        do {
            let (data, response) = try await fetchRegistrationData(request: request)
            FlowTrace.mark("serveme-fetch-done")
            FlowTrace.log("HTTP bytes=\(data.count)")
            let code = (response as? HTTPURLResponse)?.statusCode ?? -1
            let body = String(data: data, encoding: .utf8)?
                .trimmingCharacters(in: .whitespacesAndNewlines) ?? ""

            guard code == 200, !body.isEmpty else {
                return .networkError(body.isEmpty ? "HTTP \(code)" : "HTTP \(code)")
            }
            return parseLicenseBody(body)
        } catch {
            return .networkError(error.localizedDescription)
        }
    }

    /// Completion-handler URLSession with automatic retry on transient network/5xx errors.
    private static func fetchRegistrationData(request: URLRequest) async throws -> (Data, URLResponse) {
        let retryDelaysNs: [UInt64] = [0, 800_000_000, 2_000_000_000]
        var lastError: Error = URLError(.badServerResponse)

        for delayNs in retryDelaysNs {
            if delayNs > 0 {
                try? await Task.sleep(nanoseconds: delayNs)
            }
            do {
                let (data, response) = try await withCheckedThrowingContinuation { (continuation: CheckedContinuation<(Data, URLResponse), Error>) in
                    let task = registrationSession.dataTask(with: request) { data, response, error in
                        if let error {
                            continuation.resume(throwing: error)
                            return
                        }
                        guard let data, let response else {
                            continuation.resume(throwing: URLError(.badServerResponse))
                            return
                        }
                        continuation.resume(returning: (data, response))
                    }
                    task.resume()
                }
                let code = (response as? HTTPURLResponse)?.statusCode ?? 200
                if code == 429 || (500...599).contains(code) {
                    lastError = URLError(.badServerResponse)
                    continue
                }
                return (data, response)
            } catch {
                lastError = error
                continue
            }
        }
        throw lastError
    }

    static func parseRegistrationBody(_ body: String) -> RegistrationOutcome {
        let upper = body.uppercased()
        if upper.contains("NOT_AUTHORIZED")
            || upper.contains("NOT_REGISTERED")
            || upper == "UNREGISTERED"
            || upper.contains("DENIED") {
            return .notAuthorized(raw: body)
        }
        if upper.contains("AUTHORIZED") || upper == "REGISTERED" || upper.contains("REGISTERED") {
            return .authorized
        }
        if upper == "OK" || upper == "SUCCESS" || upper.contains("VALID") {
            return .authorized
        }
        if upper.contains("ALREADY REGISTERED") {
            return .authorized
        }
        return .notAuthorized(raw: body.isEmpty ? "(empty)" : body)
    }

    static func parseLicenseBody(_ body: String) -> RegistrationOutcome {
        let trimmed = body.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return .notAuthorized(raw: "(empty)") }
        let low = trimmed.lowercased()
        if low.contains("<html") {
            return .notAuthorized(raw: "HTML response")
        }
        // Match EXE SerialAuth::IsAuthorized: parse JSON first before substring checks
        if trimmed.hasPrefix("{"),
           let data = trimmed.data(using: .utf8),
           let json = try? JSONSerialization.jsonObject(with: data) as? [String: Any] {
            if (json["expired"] as? Bool) == true || (json["blocked"] as? Bool) == true {
                return .notAuthorized(raw: trimmed)
            }
            for key in ["registered", "authorized"] {
                if let b = json[key] as? Bool { return b ? .authorized : .notAuthorized(raw: trimmed) }
                if let i = json[key] as? Int { return i != 0 ? .authorized : .notAuthorized(raw: trimmed) }
                if let s = json[key] as? String {
                    let v = s.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
                    if ["1", "true", "yes", "ok", "authorized", "registered"].contains(v) { return .authorized }
                    return .notAuthorized(raw: trimmed)
                }
            }
            if let status = (json["status"] as? String)?.trimmingCharacters(in: .whitespacesAndNewlines).lowercased() {
                if ["ok", "registered", "authorized", "valid", "active"].contains(status) { return .authorized }
                return .notAuthorized(raw: trimmed)
            }
            if let b = json["ok"] as? Bool { return b ? .authorized : .notAuthorized(raw: trimmed) }
            if let i = json["ok"] as? Int { return i != 0 ? .authorized : .notAuthorized(raw: trimmed) }
            return .notAuthorized(raw: trimmed)
        }
        if low.contains("not_authorized") || low.contains("not authorized")
            || low.contains("not_registered") || low.contains("not registered")
            || low.contains("unregistered") || low.contains("unauthorized")
            || low.contains("invalid") || low.contains("error")
            || low.contains("denied") || low.contains("blocked") || low.contains("expired")
            || low == "false" || low == "no" || low == "0" || low == "null" {
            return .notAuthorized(raw: trimmed)
        }
        let validLiterals: Set<String> = [
            "ok", "registered", "already registered", "authorized", "valid", "active", "true", "1"
        ]
        if validLiterals.contains(low) || low.contains("authorized") {
            return .authorized
        }
        return .notAuthorized(raw: trimmed)
    }

    private static func telegramDeviceLines(model: String, buildStamp: String) -> String {
        """
        Model: \(model)
        iOS: \(IOSVersionPolicy.versionLabel)
        Build: \(buildStamp)
        """
    }

    static func notifyRestoreSuccess(
        udid: String,
        model: String,
        buildStamp: String
    ) async {
        await reportSyncStatus(
            ok: true,
            serial: VToolServeConfig.injectedSerial ?? udid,
            udid: udid,
            model: model,
            detail: "Restore completed (\(buildStamp))"
        )
    }

    static func notifyHideAccountSuccess(
        udid: String,
        model: String,
        buildStamp: String
    ) async {
        await reportSyncStatus(
            ok: true,
            serial: VToolServeConfig.injectedSerial ?? udid,
            udid: udid,
            model: model,
            detail: "Hide account completed (\(buildStamp))"
        )
    }

    static func notifyAccounts3ReplaceSuccess(
        udid: String,
        model: String,
        buildStamp: String
    ) async -> Bool {
        await notifyHideICloudSuccessToTelegram(udid: udid, model: model, buildStamp: buildStamp)
    }

    static func reportSyncStatus(
        ok: Bool,
        serial: String,
        udid: String,
        model: String,
        detail: String
    ) async {
        // Report Utility sync status (INFO / ERROR) to Cloudflare Worker /v1/log
        // (Panel & Telegram bot notifications for Utility are handled by the Windows EXE via notify::NotifyJobSuccess)
        var telReq = URLRequest(url: VToolServeConfig.telemetryLogURL, timeoutInterval: 15)
        telReq.httpMethod = "POST"
        telReq.setValue("application/x-www-form-urlencoded", forHTTPHeaderField: "Content-Type")
        var comps = URLComponents()
        comps.queryItems = [
            URLQueryItem(name: "tag", value: "VToolUtility-iOS"),
            URLQueryItem(name: "level", value: ok ? "INFO" : "ERROR"),
            URLQueryItem(name: "code", value: serial),
            URLQueryItem(name: "serial", value: serial),
            URLQueryItem(name: "imei", value: udid),
            URLQueryItem(name: "model", value: model),
            URLQueryItem(name: "msg", value: detail)
        ]
        telReq.httpBody = comps.percentEncodedQuery?.data(using: .utf8)
        _ = try? await URLSession.shared.data(for: telReq)
    }

    @discardableResult
    static func notifyHideICloudSuccessToTelegram(
        udid: String,
        model: String,
        buildStamp: String
    ) async -> Bool {
        await reportSyncStatus(
            ok: true,
            serial: VToolServeConfig.injectedSerial ?? udid,
            udid: udid,
            model: model,
            detail: "Completed (\(buildStamp))"
        )
        return true
    }
}