#include "restore.hpp"
#include "dl.hpp"
#include "util.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstring>
#include <vector>

namespace ng {

static bool ensure_embedded_libimobiledevice(std::wstring& out_dir) {
    wchar_t tmpBase[MAX_PATH]{};
    DWORD n = GetTempPathW(MAX_PATH, tmpBase);
    if (n == 0 || n >= MAX_PATH) return false;
    std::wstring dir = std::wstring(tmpBase) + L"vthp_libimobiledevice";
    std::wstring exeCheck = dir + L"\\idevicebackup2.exe";
    if (GetFileAttributesW(exeCheck.c_str()) != INVALID_FILE_ATTRIBUTES) {
        out_dir = dir;
        return true;
    }

    HRSRC hRes = FindResourceA(nullptr, MAKEINTRESOURCEA(102), RT_RCDATA);
    if (!hRes) return false;
    HGLOBAL hMem = LoadResource(nullptr, hRes);
    if (!hMem) return false;
    DWORD sz = SizeofResource(nullptr, hRes);
    const void* ptr = LockResource(hMem);
    if (!ptr || sz == 0) return false;

    CreateDirectoryW(dir.c_str(), nullptr);
    std::wstring zipPath = std::wstring(tmpBase) + L"vthp_libimobiledevice.zip";
    if (!write_file(w_to_utf8(zipPath), ptr, sz)) return false;

    std::wstring cmd = L"tar.exe -xf \"" + zipPath + L"\" -C \"" + dir + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(L'\0');
    if (CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 30000);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    DeleteFileW(zipPath.c_str());

    if (GetFileAttributesW(exeCheck.c_str()) != INVALID_FILE_ATTRIBUTES) {
        out_dir = dir;
        return true;
    }
    return false;
}

static bool run_idevicebackup2_restore(const std::string& udid, const std::string& backup_root, bool reboot, int* out_err) {
    wchar_t exePath[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::wstring exeDir(exePath);
    size_t pos = exeDir.find_last_of(L"\\/");
    exeDir = (pos == std::wstring::npos) ? L"." : exeDir.substr(0, pos);

    std::wstring libDir = exeDir + L"\\libimobiledevice";
    std::wstring toolExe = libDir + L"\\idevicebackup2.exe";
    if (GetFileAttributesW(toolExe.c_str()) == INVALID_FILE_ATTRIBUTES) {
        if (!ensure_embedded_libimobiledevice(libDir)) {
            return false;
        }
        toolExe = libDir + L"\\idevicebackup2.exe";
    }

    std::wstring cmd = L"\"" + toolExe + L"\" restore -u " + utf8_to_w(udid) +
                       L" -s " + utf8_to_w(udid) + L" --system --settings";
    if (reboot) cmd += L" --reboot";
    cmd += L" \"" + utf8_to_w(backup_root) + L"\"";

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE hRead = nullptr, hWrite = nullptr;
    if (!CreatePipe(&hRead, &hWrite, &sa, 0)) return false;
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = hWrite;
    si.hStdError = hWrite;

    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(L'\0');

    log("[i] Running restore via libimobiledevice\\idevicebackup2.exe...");
    BOOL okProc = CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, TRUE,
                                 CREATE_NO_WINDOW, nullptr, libDir.c_str(), &si, &pi);
    CloseHandle(hWrite);
    if (!okProc) {
        CloseHandle(hRead);
        return false;
    }

    std::string output;
    std::string pending;
    char buf[1024];
    DWORD startTick = GetTickCount();
    const DWORD kTimeoutMs = 90000;
    while (true) {
        DWORD avail = 0;
        if (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            DWORD toRead = (avail < sizeof(buf) - 1) ? avail : static_cast<DWORD>(sizeof(buf) - 1);
            DWORD bytesRead = 0;
            if (ReadFile(hRead, buf, toRead, &bytesRead, nullptr) && bytesRead > 0) {
                buf[bytesRead] = '\0';
                output += buf;
                pending += buf;
                size_t nl = std::string::npos;
                while ((nl = pending.find('\n')) != std::string::npos) {
                    std::string line = pending.substr(0, nl);
                    pending.erase(0, nl + 1);
                    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
                    if (!line.empty()) {
                        log("[libimb] " + line);
                        if (line.find("211") != std::string::npos && out_err) *out_err = 211;
                        if (line.find("-45") != std::string::npos && out_err) *out_err = -45;
                    }
                }
                continue;
            }
        }
        DWORD w = WaitForSingleObject(pi.hProcess, 50);
        if (w == WAIT_OBJECT_0) {
            // Drain any remaining bytes after process exit
            while (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                DWORD toRead = (avail < sizeof(buf) - 1) ? avail : static_cast<DWORD>(sizeof(buf) - 1);
                DWORD bytesRead = 0;
                if (!ReadFile(hRead, buf, toRead, &bytesRead, nullptr) || bytesRead == 0) break;
                buf[bytesRead] = '\0';
                output += buf;
                pending += buf;
            }
            break;
        }
        if (GetTickCount() - startTick > kTimeoutMs) {
            log("[!] idevicebackup2.exe timed out; falling back to native mobilebackup2...");
            TerminateProcess(pi.hProcess, 1);
            CloseHandle(hRead);
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
            return false;
        }
    }
    CloseHandle(hRead);

    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);

    if (!pending.empty()) {
        while (!pending.empty() && (pending.back() == '\r' || pending.back() == ' ')) pending.pop_back();
        if (!pending.empty()) {
            log("[libimb] " + pending);
            if (pending.find("211") != std::string::npos && out_err) *out_err = 211;
            if (pending.find("-45") != std::string::npos && out_err) *out_err = -45;
        }
    }

    if (exitCode == 0 && (output.find("Restore Successful") != std::string::npos ||
                          output.find("Finished") != std::string::npos ||
                          output.find("ErrorCode") == std::string::npos)) {
        log("[i] idevicebackup2 restore complete");
        return true;
    }
    return false;
}

static bool recv_u32_be(Dl& dl, uint32_t& out) {
    uint8_t b[4]{};
    if (!dl.stream.recv_all(b, 4)) return false;
    out = (static_cast<uint32_t>(b[0]) << 24) |
          (static_cast<uint32_t>(b[1]) << 16) |
          (static_cast<uint32_t>(b[2]) << 8) |
          static_cast<uint32_t>(b[3]);
    return true;
}

static bool send_u32_be(Dl& dl, uint32_t v) {
    uint8_t b[4] = {
        static_cast<uint8_t>((v >> 24) & 0xFF),
        static_cast<uint8_t>((v >> 16) & 0xFF),
        static_cast<uint8_t>((v >> 8) & 0xFF),
        static_cast<uint8_t>(v & 0xFF)
    };
    return dl_send_raw(dl, b, 4);
}

static bool send_file_for_restore(Dl& dl, const std::string& backup_dir, const std::string& rel_name) {
    // mobilebackup2 may request "<udid>/<file>" or "<file>"
    std::string clean_name = rel_name;
    size_t slash = clean_name.find_last_of("/\\");
    std::string base_name = (slash == std::string::npos) ? clean_name : clean_name.substr(slash + 1);
    std::string full = path_join(backup_dir, clean_name);
    if (!file_exists(full)) full = path_join(backup_dir, base_name);

    uint32_t name_len = static_cast<uint32_t>(rel_name.size());
    if (!send_u32_be(dl, name_len) || !dl_send_raw(dl, rel_name.data(), name_len)) return false;

    std::vector<uint8_t> data;
    if (!read_file(full, data)) {
        // Send error code 0x06 (file not found)
        uint8_t hdr[5] = {0, 0, 0, 1, 0x06};
        return dl_send_raw(dl, hdr, 5);
    }

    size_t off = 0;
    while (off < data.size()) {
        size_t chunk = (data.size() - off > 65536) ? 65536 : (data.size() - off);
        if (!send_u32_be(dl, static_cast<uint32_t>(chunk + 1))) return false;
        uint8_t code = 0x0C; // FILE_DATA
        if (!dl_send_raw(dl, &code, 1)) return false;
        if (!dl_send_raw(dl, data.data() + off, chunk)) return false;
        off += chunk;
    }
    // End of file marker
    uint8_t eof[5] = {0, 0, 0, 1, 0x00};
    return dl_send_raw(dl, eof, 5);
}

namespace {
constexpr uint64_t AFC_MAGIC_R = 0x4141504C36414643ULL;
constexpr uint64_t AFC_OP_FILE_OPEN_R = 0x0000000DULL;
constexpr uint64_t AFC_OP_FILE_OPEN_RES_R = 0x0000000EULL;
constexpr uint64_t AFC_OP_FILE_CLOSE_R = 0x00000014ULL;
constexpr uint64_t AFC_OP_FILE_LOCK_R = 0x0000001BULL;

struct AfcHdrR {
    uint64_t magic;
    uint64_t entire_length;
    uint64_t this_length;
    uint64_t packet_num;
    uint64_t operation;
};

bool afc_cmd(SocketStream& s, uint64_t& pkt, uint64_t op, const void* extra, size_t extra_len, AfcHdrR& out_h, std::vector<uint8_t>& out_b) {
    AfcHdrR h{AFC_MAGIC_R, sizeof(AfcHdrR) + extra_len, sizeof(AfcHdrR) + extra_len, ++pkt, op};
    if (!s.send_all(&h, sizeof(h))) return false;
    if (extra_len > 0 && !s.send_all(extra, extra_len)) return false;
    if (!s.recv_all(&out_h, sizeof(out_h))) return false;
    if (out_h.magic != AFC_MAGIC_R || out_h.entire_length < sizeof(AfcHdrR)) return false;
    size_t rem = static_cast<size_t>(out_h.entire_length - sizeof(AfcHdrR));
    out_b.resize(rem);
    return rem == 0 || s.recv_all(out_b.data(), rem);
}

void np_post(SocketStream& np, const std::string& name) {
    if (!np.is_open()) return;
    PlistNode msg = PlistNode::make_dict();
    msg.set("Command", PlistNode::make_string("PostNotification"));
    msg.set("Name", PlistNode::make_string(name));
    np.send_plist(msg);
}
} // namespace

bool perform_restore(Device& dev, const std::string& backup_root, bool reboot, int* out_err) {
    std::string backup_dir = path_join(backup_root, dev.udid);
    if (!file_exists(path_join(backup_dir, "Manifest.plist"))) {
        log("[!] backup dir missing Manifest.plist: " + backup_dir);
        return false;
    }

    int iosMajor = 0;
    if (!dev.product_version.empty()) {
        try { iosMajor = std::stoi(dev.product_version); } catch (...) {}
    }

    if (iosMajor < 27) {
        int localErr = 0;
        if (run_idevicebackup2_restore(dev.udid, backup_root, reboot, &localErr)) {
            return true;
        }
        if (localErr == 211 || localErr == -45) {
            if (out_err) *out_err = localErr;
            return false;
        }
    } else {
        log("[i] iOS >= 27 detected -> using native mobilebackup2 restore...");
    }

    // Acquire sync lock via notification_proxy + AFC (matching original ThaiHiddenPro.exe)
    SocketStream np;
    dev.connect_service("com.apple.mobile.notification_proxy", np);
    np_post(np, "com.apple.itunes-mobdev.syncWillStart");

    SocketStream afc;
    uint64_t afc_pkt = 0;
    uint64_t lock_handle = 0;
    if (dev.connect_service("com.apple.afc", afc)) {
        const char lockPath[] = "/com.apple.itunes.lock_sync";
        uint64_t mode = 3; // RW
        std::vector<uint8_t> req(8 + sizeof(lockPath));
        std::memcpy(req.data(), &mode, 8);
        std::memcpy(req.data() + 8, lockPath, sizeof(lockPath));
        AfcHdrR rh{};
        std::vector<uint8_t> rb;
        if (afc_cmd(afc, afc_pkt, AFC_OP_FILE_OPEN_R, req.data(), req.size(), rh, rb) &&
            rh.operation == AFC_OP_FILE_OPEN_RES_R && rb.size() >= 8) {
            std::memcpy(&lock_handle, rb.data(), 8);
            uint64_t lockReq[2] = {lock_handle, 2 | 4}; // LOCK_EX | LOCK_NB
            afc_cmd(afc, afc_pkt, AFC_OP_FILE_LOCK_R, lockReq, sizeof(lockReq), rh, rb);
        }
    }
    np_post(np, "com.apple.itunes-mobdev.syncDidStart");

    Dl dl;
    std::string err;
    if (!dl_open_service(dev, "com.apple.mobilebackup2", dl, err)) {
        log("[!] " + err);
        return false;
    }
    if (!dl_handshake(dl, err)) {
        log("[!] " + err);
        dl_close(dl);
        return false;
    }

    double proto_ver = 0.0;
    if (!dl_hello(dl, proto_ver, err)) {
        log("[!] " + err);
        dl_close(dl);
        return false;
    }
    logf("[i] mobilebackup2 protocol %.1f", proto_ver);

    PlistNode opts = PlistNode::make_dict();
    opts.set("RestoreSystemFiles", PlistNode::make_bool(true));
    opts.set("RestoreShouldReboot", PlistNode::make_bool(reboot));
    opts.set("RestoreDontCopyBackup", PlistNode::make_bool(true));
    opts.set("RestorePreserveSettings", PlistNode::make_bool(true));
    opts.set("RemoveItemsNotRestored", PlistNode::make_bool(false));

    PlistNode req = PlistNode::make_dict();
    req.set("MessageName", PlistNode::make_string("Restore"));
    req.set("TargetIdentifier", PlistNode::make_string(dev.udid));
    req.set("SourceIdentifier", PlistNode::make_string(dev.udid));
    req.set("Options", std::move(opts));

    PlistNode proc = PlistNode::make_array();
    proc.arr_val.push_back(PlistNode::make_string("DLMessageProcessMessage"));
    proc.arr_val.push_back(std::move(req));
    if (!dl_send_plist(dl, proc)) {
        log("[!] could not send Restore request");
        dl_close(dl);
        return false;
    }

    bool ok = false;
    while (true) {
        PlistNode msg;
        std::string cmd;
        if (!dl_recv_message(dl, msg, cmd)) {
            log("[!] lost connection to device - device may have restarted");
            break;
        }
        log("[mb2] <- " + cmd);
        if (cmd == "DLMessageDisconnect") {
            break;
        }
        if (cmd == "DLMessageDownloadFiles" && msg.arr_val.size() >= 2 && msg.arr_val[1].is_array()) {
            for (const auto& f : msg.arr_val[1].arr_val) {
                log("[mb2] send: " + f.as_string());
                send_file_for_restore(dl, backup_dir, f.as_string());
            }
            send_u32_be(dl, 0); // end of batch
            dl_send_status(dl, 0, "Success", PlistNode::make_dict());
        } else if (cmd == "DLMessageUploadFiles") {
            // Device sends files to PC until 0-length filename
            while (true) {
                uint32_t nameLen = 0;
                if (!recv_u32_be(dl, nameLen) || nameLen == 0) break;
                std::vector<uint8_t> nameBuf(nameLen);
                if (!dl.stream.recv_all(nameBuf.data(), nameLen)) break;
                while (true) {
                    uint32_t pktLen = 0;
                    if (!recv_u32_be(dl, pktLen) || pktLen == 0) break;
                    std::vector<uint8_t> pkt(pktLen);
                    if (!dl.stream.recv_all(pkt.data(), pktLen)) break;
                    uint8_t code = pkt[0];
                    if (code != 0x0C) break; // 0x00 = EOF, 0x06 = err
                }
            }
            dl_send_status(dl, 0, "Success", PlistNode::make_dict());
        } else if (cmd == "DLMessageGetFreeDiskSpace") {
            dl_send_status(dl, 0, "Success", PlistNode::make_int(100LL * 1024 * 1024 * 1024));
        } else if (cmd == "DLMessageCreateDirectory" || cmd == "DLMessageMoveItems" ||
                   cmd == "DLMessageRemoveItems" || cmd == "DLMessageCopyItem" ||
                   cmd == "DLMessagePurgeDiskSpace") {
            dl_send_status(dl, 0, "Success", PlistNode::make_dict());
        } else if (cmd == "DLMessageProcessMessage" && msg.arr_val.size() >= 2) {
            const PlistNode& body = msg.arr_val[1];
            auto* errCode = body.get("ErrorCode");
            int code = errCode ? static_cast<int>(errCode->as_int()) : 0;
            if (code == 0) {
                log("[i] restore complete");
                ok = true;
            } else {
                std::string desc = body.get("ErrorDescription") ? body.get("ErrorDescription")->as_string() : "unknown";
                logf("[!] restore error %d: %s", code, desc.c_str());
                if (out_err) *out_err = code;
            }
            break;
        } else {
            dl_send_status(dl, 0, "Success", PlistNode::make_dict());
        }
    }

    dl_send_disconnect(dl);
    dl_close(dl);

    if (lock_handle != 0 && afc.is_open()) {
        AfcHdrR rh{};
        std::vector<uint8_t> rb;
        uint64_t unlockReq[2] = {lock_handle, 8}; // LOCK_UN
        afc_cmd(afc, afc_pkt, AFC_OP_FILE_LOCK_R, unlockReq, sizeof(unlockReq), rh, rb);
        afc_cmd(afc, afc_pkt, AFC_OP_FILE_CLOSE_R, &lock_handle, 8, rh, rb);
    }
    afc.close();
    np_post(np, "com.apple.itunes-mobdev.syncDidFinish");
    np.close();
    return ok;
}

} // namespace ng
