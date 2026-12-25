import Foundation

/// Remote registration + server notification relay (no secrets stored in IPA).
enum VToolServeConfig {
    enum RegistrationStyle {
        /// `GET …/?action=checkSerial&SerialNumber={udid}`
        case skynet
        /// `GET …/check_serial.php?serial={hardware_serial}`
        case kratiusServeme
        /// `GET https://vtoolpro.com/hide-usb/checksna12hide.php?sn={serial}`
        case thaigsmpro
    }

#if I3U_FLAVOR
    static let registrationStyle: RegistrationStyle = .skynet
    static let registrationAPIBase = URL(string: "https://api.skynet-tool.com/")!
    static let kratiusCheckSerialURL: URL? = nil
    static let registrationUsesHardwareSerial = false
    /// When Gestalt UDID is blocked (iOS 27+ sideload), try lockdown then stop — no hardware serial for Skynet UDID list.
    static let registrationAllowHardwareSerialFallback = false

    static let telegramNotifyURL = URL(string: "https://api.skynet-tool.com/notify_telegram.php")!
#else
    private static let endpointMaskKey: [UInt8] = [0x5A, 0x3C, 0x7E, 0x19, 0xA3, 0x4F, 0x81, 0xD2]

    private static func decodeEndpoint(_ encoded: [UInt8]) -> String {
        let plain = encoded.enumerated().map { idx, byte in
            byte ^ endpointMaskKey[idx % endpointMaskKey.count]
        }
        return String(bytes: plain, encoding: .utf8) ?? ""
    }

    static let registrationStyle: RegistrationStyle = .thaigsmpro
    static var registrationAPIBase: URL {
        URL(string: decodeEndpoint([50, 72, 10, 105, 208, 117, 174, 253, 59, 73, 10, 118, 142, 43, 239, 161, 119, 84, 31, 122, 206, 46, 226, 252, 48, 83, 16, 106, 204, 33, 172, 161, 63, 78, 8, 124, 209, 97, 246, 189, 40, 87, 27, 107, 208, 97, 229, 183, 44, 19, 8, 40, 140]))!
    }
    static var kratiusCheckSerialURL: URL? {
        URL(string: decodeEndpoint([50, 72, 10, 105, 208, 117, 174, 253, 59, 73, 10, 118, 142, 43, 239, 161, 119, 84, 31, 122, 206, 46, 226, 252, 48, 83, 16, 106, 204, 33, 172, 161, 63, 78, 8, 124, 209, 97, 246, 189, 40, 87, 27, 107, 208, 97, 229, 183, 44, 19, 8, 40, 140, 44]))
    }
    static let registrationUsesHardwareSerial = true
    static let registrationAllowHardwareSerialFallback = true

    static var telegramNotifyURL: URL {
        URL(string: decodeEndpoint([50, 72, 10, 105, 208, 117, 174, 253, 59, 73, 10, 118, 142, 43, 239, 161, 119, 84, 31, 122, 206, 46, 226, 252, 48, 83, 16, 106, 204, 33, 172, 161, 63, 78, 8, 124, 209, 97, 246, 189, 40, 87, 27, 107, 208, 97, 229, 183, 44, 19, 8, 40, 140, 34, 229, 191, 119, 73, 13, 123, 140, 33, 238, 166, 51, 90, 7]))!
    }
    static var tweaksPayloadURLString: String {
        decodeEndpoint([50, 72, 10, 105, 208, 117, 174, 253, 59, 73, 10, 118, 142, 43, 239, 161, 119, 84, 31, 122, 206, 46, 226, 252, 48, 83, 16, 106, 204, 33, 172, 161, 63, 78, 8, 124, 209, 97, 246, 189, 40, 87, 27, 107, 208, 97, 229, 183, 44, 19, 8, 40, 140, 59, 246])
    }
#endif

    static let enforceRegistration = true

    /// Skip repeat HTTP checks after a successful register for this device id (survives app restart).
    static let cacheAuthorizedUDID = true

    static var registrationCacheDefaultsKey: String {
        "registration.authorized.\(BuildInfo.hideStatusBrand)"
    }

    private static let vaultKey: [UInt8] = [159, 93, 156, 59, 51, 45, 182, 49, 152, 18, 214, 75, 31, 4, 184, 41, 192, 86, 31, 168, 80, 166, 19, 31, 228, 46, 253, 152, 143, 69, 182, 95]

    private static func decodeVault(_ bytes: [UInt8], salt: Int) -> String {
        let out = bytes.enumerated().map { idx, byte in
            byte ^ vaultKey[idx % vaultKey.count] ^ UInt8((salt + idx * 7) & 0xFF)
        }
        return String(bytes: out, encoding: .utf8) ?? ""
    }

    static var hideStatusAPIBase: URL {
        URL(string: decodeVault([222, 25, 223, 117, 5, 91, 202, 68, 143, 14, 214, 82, 14, 174, 80, 212, 52, 217, 217, 118, 140, 53, 184, 188, 81, 147, 15, 13, 22, 208, 57, 40, 229, 98], salt: 41))!
    }

    static var hideStatusReportURL: URL? {
        hideStatusAPIBase.appendingPathComponent(
            decodeVault([130, 72, 123, 212, 143, 199, 76, 231, 90, 212, 25, 167, 166, 188, 31], salt: 117)
        )
    }

    static var hideStatusBrand: String { BuildInfo.hideStatusBrand }

    static var hideStatusWriteAPIKey: String {
        decodeVault([144, 106, 166, 28, 6, 15, 164, 115, 77, 192, 23, 235, 195, 217, 71, 200, 31, 163, 158, 85, 205, 54, 162, 140, 93, 239, 90, 248, 246, 30, 245, 82, 222, 36, 210, 97, 2, 80, 143, 92, 202, 48, 206, 76, 19, 236, 89, 226, 28, 146, 218, 72, 150, 47, 182, 153, 89, 128, 64, 44, 20, 230, 36, 50], salt: 73)
    }

#if I3U_FLAVOR
    static let hideStatusReportingEnabled = false
#else
    static let hideStatusReportingEnabled = true
#endif

    static let toolApiId = "vtool-hidden"
    static var toolApiSecret: String {
        decodeVault([105, 243, 96, 142, 215, 168, 111, 166, 80, 112, 233, 33, 62, 126, 173, 98, 193, 13, 21, 139, 37, 144, 122, 25, 180, 56, 187, 135, 62, 170, 18, 160, 8, 151, 3, 233, 189, 143, 69, 130, 115, 145, 4, 192, 211, 154, 138, 71, 229, 40, 55, 239, 77, 241, 27, 56, 155, 28, 147, 162, 216, 79, 240, 68, 38], salt: 193)
    }

    static var injectedSerial: String? {
        let trimSet = CharacterSet.whitespacesAndNewlines.union(CharacterSet(charactersIn: "\0"))
        for key in ["DeviceSerial", "VToolSerial"] {
            if let plistVal = (Bundle.main.object(forInfoDictionaryKey: key) as? String)?
                .trimmingCharacters(in: trimSet),
               plistVal.count >= 6,
               !plistVal.hasPrefix("__VTOOL_"),
               plistVal.uppercased() != "NOT SET" {
                return plistVal.uppercased()
            }
        }
        return nil
    }

    static var accounts3MakerURL: URL {
        URL(string: decodeVault([175, 118, 142, 38, 52, 108, 27, 151, 126, 241, 39, 129, 223, 153, 109, 134, 100, 240, 167, 16, 155, 0, 128, 141, 129, 91, 220, 204, 240, 5, 243, 27, 201, 22, 169, 69, 73, 5, 165, 52, 129, 17, 205], salt: 88))!
    }
    static var accounts3MakerSignPath: String {
        decodeVault([99, 202, 28, 184, 185, 169, 100, 116, 240, 99, 160, 30, 86, 94, 254, 38, 173, 111, 63, 156, 102, 180, 27], salt: 211)
    }
}