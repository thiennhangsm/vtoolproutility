import Foundation
import Darwin

/// Request a full device reboot (TrollStore / privileged sideload contexts).
enum DeviceReboot {
    private typealias RebootFn = @convention(c) (Int32) -> Int32

    @MainActor
    static func trigger() -> Bool {
        if spawnSystemReboot() { return true }
        if callKernelReboot() { return true }
        return false
    }

    private static func spawnSystemReboot() -> Bool {
        let paths = ["/usr/sbin/reboot", "/sbin/reboot"]
        for path in paths {
            guard FileManager.default.isExecutableFile(atPath: path) else { continue }
            var pid: pid_t = 0
            let argv: [UnsafeMutablePointer<CChar>?] = [strdup(path), nil]
            defer { free(argv[0]) }
            let status = posix_spawn(&pid, path, nil, nil, argv, environ)
            if status == 0 { return true }
        }
        return false
    }

    private static func callKernelReboot() -> Bool {
        guard let handle = dlopen(nil, RTLD_LAZY) else { return false }
        defer { dlclose(handle) }
        guard let symbol = dlsym(handle, "reboot") else { return false }
        let rebootFn = unsafeBitCast(symbol, to: RebootFn.self)
        _ = rebootFn(0)
        return false
    }
}