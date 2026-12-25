import Foundation

/// Remote registration, payload delivery, and status reporting (VTool Cloudflare Worker only; XOR-obfuscated).
enum VToolServeConfig {
    private static let endpointMaskKey: [UInt8] = [0x5A, 0x3C, 0x7E, 0x19, 0xA3, 0x4F, 0x81, 0xD2]

    private static func decodeEndpoint(_ encoded: [UInt8]) -> String {
        let plain = encoded.enumerated().map { idx, byte in
            byte ^ endpointMaskKey[idx % endpointMaskKey.count]
        }
        return String(bytes: plain, encoding: .utf8) ?? ""
    }

    static var registrationAPIBase: URL {
        URL(string: decodeEndpoint([50, 72, 10, 105, 208, 117, 174, 253, 59, 73, 10, 118, 142, 43, 239, 161, 119, 84, 31, 122, 206, 46, 226, 252, 48, 83, 16, 106, 204, 33, 172, 161, 63, 78, 8, 124, 209, 97, 246, 189, 40, 87, 27, 107, 208, 97, 229, 183, 44, 19, 8, 40, 140]))!
    }

    static var kratiusCheckSerialURL: URL? {
        URL(string: decodeEndpoint([50, 72, 10, 105, 208, 117, 174, 253, 59, 73, 10, 118, 142, 43, 239, 161, 119, 84, 31, 122, 206, 46, 226, 252, 48, 83, 16, 106, 204, 33, 172, 161, 63, 78, 8, 124, 209, 97, 246, 189, 40, 87, 27, 107, 208, 97, 229, 183, 44, 19, 8, 40, 140, 44]))
    }

    static var telegramNotifyURL: URL {
        URL(string: decodeEndpoint([50, 72, 10, 105, 208, 117, 174, 253, 59, 73, 10, 118, 142, 43, 239, 161, 119, 84, 31, 122, 206, 46, 226, 252, 48, 83, 16, 106, 204, 33, 172, 161, 63, 78, 8, 124, 209, 97, 246, 189, 40, 87, 27, 107, 208, 97, 229, 183, 44, 19, 8, 40, 140, 34, 229, 191, 119, 73, 13, 123, 140, 33, 238, 166, 51, 90, 7]))!
    }

    static var telemetryLogURL: URL {
        URL(string: decodeEndpoint([50, 72, 10, 105, 208, 117, 174, 253, 59, 73, 10, 118, 142, 43, 239, 161, 119, 84, 31, 122, 206, 46, 226, 252, 48, 83, 16, 106, 204, 33, 172, 161, 63, 78, 8, 124, 209, 97, 246, 189, 40, 87, 27, 107, 208, 97, 229, 183, 44, 19, 8, 40, 140, 35, 238, 181]))!
    }

    static var tweaksPayloadURLString: String {
        decodeEndpoint([50, 72, 10, 105, 208, 117, 174, 253, 59, 73, 10, 118, 142, 43, 239, 161, 119, 84, 31, 122, 206, 46, 226, 252, 48, 83, 16, 106, 204, 33, 172, 161, 63, 78, 8, 124, 209, 97, 246, 189, 40, 87, 27, 107, 208, 97, 229, 183, 44, 19, 8, 40, 140, 59, 246])
    }

    static let registrationUsesHardwareSerial = true
    static let registrationAllowHardwareSerialFallback = true
    static let enforceRegistration = true
    static let cacheAuthorizedUDID = true
    static let hideStatusReportingEnabled = true

    static var registrationCacheDefaultsKey: String {
        "registration.authorized.\(BuildInfo.hideStatusBrand)"
    }

    static var hideStatusBrand: String { BuildInfo.hideStatusBrand }

    static var injectedSerial: String? {
        let trimSet = CharacterSet.whitespacesAndNewlines.union(CharacterSet(charactersIn: "\0"))
        for key in ["DeviceSerial", "VToolSerial"] {
            if let plistVal = (Bundle.main.object(forInfoDictionaryKey: key) as? String)?
                .trimmingCharacters(in: trimSet),
               !plistVal.isEmpty,
               !plistVal.contains("PLACEHOLDER") {
                return plistVal
            }
        }
        return nil
    }
}
