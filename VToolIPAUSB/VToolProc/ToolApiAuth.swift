import Foundation

enum ToolApiAuth {
    static func signedGETHeaders(pathWithQuery: String, method: String = "GET") -> [String: String] {
        _ = pathWithQuery
        _ = method
        return [
            "User-Agent": BuildInfo.toolApiUserAgent,
        ]
    }
}
