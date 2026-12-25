import Foundation

/// Loads bundled `Accounts3.sqlite` from the IPA (no network download on device).
enum Accounts3PayloadClient {
    static let targetDirPath = "/private/var/mobile/Library/Accounts"
    static let leafName = "Accounts3.sqlite"
    static let bundleResourceName = "Accounts3"

    enum LoadError: LocalizedError {
        case missingFromBundle
        case readFailed(String)
        case invalidPayload(String)

        var errorDescription: String? {
            switch self {
            case .missingFromBundle:
                return "Accounts3.sqlite missing from app bundle — rebuild IPA with VToolProc/Accounts3.sqlite."
            case .readFailed(let detail): return "Could not read bundled Accounts3.sqlite: \(detail)"
            case .invalidPayload(let r): return r
            }
        }
    }

    /// Read + validate off the main actor (mapped bundle reads have crashed on some iOS 26 builds).
    static func loadBundledPayloadAsync() async -> Result<Data, LoadError> {
        await Task.detached(priority: .userInitiated) {
            loadBundledPayloadSync()
        }.value
    }

    private static func loadBundledPayloadSync() -> Result<Data, LoadError> {
        guard let url = Bundle.main.url(forResource: bundleResourceName, withExtension: "sqlite") else {
            FlowTrace.mark("bundle-missing")
            return .failure(.missingFromBundle)
        }
        FlowTrace.mark("bundle-url-ok")
        FlowTrace.log("bundle-load-start")

        let fm = FileManager.default
        let tmp = fm.temporaryDirectory.appendingPathComponent("VToolAccounts3-bundled.sqlite")
        do {
            FlowTrace.mark("bundle-copy-start")
            if fm.fileExists(atPath: tmp.path) { try fm.removeItem(at: tmp) }
            try fm.copyItem(at: url, to: tmp)
            FlowTrace.mark("bundle-copy-done")

            FlowTrace.mark("bundle-read-start")
            let data = try Data(contentsOf: tmp)
            FlowTrace.mark("bundle-read-done")

            switch validateSQLiteBytes(data) {
            case .success(let normalized):
                FlowTrace.mark("bundle-validate-ok")
                FlowTrace.log("bundle-load-ok bytes=\(normalized.count)")
                return .success(normalized)
            case .failure(let err):
                FlowTrace.mark("bundle-validate-fail")
                return .failure(err)
            }
        } catch {
            FlowTrace.mark("bundle-read-fail")
            return .failure(.readFailed(error.localizedDescription))
        }
    }

    static func validateSQLiteBytes(_ data: Data) -> Result<Data, LoadError> {
        if data.count >= 3, data[0] == 0xEF, data[1] == 0xBB, data[2] == 0xBF {
            let stripped = data.dropFirst(3)
            guard stripped.count >= 16 else {
                return .failure(.invalidPayload("Bundle file too small — not a SQLite DB."))
            }
            return validateSQLiteHeader(Data(stripped))
        }
        guard data.count >= 16 else {
            return .failure(.invalidPayload("Bundle file too small — not a SQLite DB."))
        }
        return validateSQLiteHeader(data)
    }

    private static func validateSQLiteHeader(_ bytes: Data) -> Result<Data, LoadError> {
        if bytes[0] == UInt8(ascii: "{") {
            let preview = String(data: bytes.prefix(256), encoding: .utf8) ?? "(binary)"
            return .failure(.invalidPayload("Bundle file is not SQLite: \(preview.prefix(120))"))
        }
        let header = "SQLite"
        if let magic = String(data: bytes.prefix(6), encoding: .ascii), magic != header {
            return .failure(.invalidPayload("Missing SQLite header (got \(magic.isEmpty ? "?" : magic))."))
        }
        return .success(bytes)
    }
}