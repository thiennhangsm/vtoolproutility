import CryptoKit
import Foundation

/// HMAC auth for `vtool.online` Maker endpoints (matches UAG / V-Tool desktop tools).
enum ToolApiAuth {
    private static let emptyBodySHA256 = "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"

    static func signedGETHeaders(pathWithQuery: String, method: String = "GET") -> [String: String] {
        let ts = String(Int(Date().timeIntervalSince1970))
        let toolId = VToolServeConfig.toolApiId
        let payload = "\(ts)|\(toolId)|\(method.uppercased())|\(pathWithQuery)|\(emptyBodySHA256)"
        let key = SymmetricKey(data: Data(VToolServeConfig.toolApiSecret.utf8))
        let sign = HMAC<SHA256>.authenticationCode(for: Data(payload.utf8), using: key)
        let signHex = sign.map { String(format: "%02x", $0) }.joined()
        return [
            "X-Tool-Id": toolId,
            "X-Tool-Ts": ts,
            "X-Tool-Sign": signHex,
            "User-Agent": BuildInfo.toolApiUserAgent,
        ]
    }
}