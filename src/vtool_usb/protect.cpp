#include "protect.hpp"
#include "obf.hpp"
#include "vmp_sdk.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <tlhelp32.h>
#include <intrin.h>

#include <atomic>
#include <cstring>
#include <cwctype>
#include <string>
#include <thread>

#pragma comment(lib, "advapi32.lib")

namespace protect {
namespace {

using NtQueryInformationProcessFn = LONG(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
using NtSetInformationThreadFn = LONG(NTAPI*)(HANDLE, ULONG, PVOID, ULONG);

std::atomic<uint64_t> g_watchdogTick{0};
std::atomic<bool> g_watchdogStarted{false};

std::wstring ToLowerW(std::wstring s) {
    for (wchar_t& c : s) {
        c = static_cast<wchar_t>(std::towlower(c));
    }
    return s;
}

VMP_NOINLINE bool CheckDebuggerAPIs() {
    VMP_BEGIN_ULTRA("Protect_CheckDebuggerAPIs");
    bool detected = false;
    do {
        if (VMP_IS_DEBUGGER()) {
            detected = true;
            break;
        }
        if (!VMP_IS_VALID_CRC()) {
            detected = true;
            break;
        }
        if (IsDebuggerPresent()) {
            detected = true;
            break;
        }

        BOOL remoteDbg = FALSE;
        if (CheckRemoteDebuggerPresent(GetCurrentProcess(), &remoteDbg) && remoteDbg) {
            detected = true;
            break;
        }

        std::wstring ntdllName = OBFW(L"ntdll.dll");
        HMODULE ntdll = GetModuleHandleW(ntdllName.c_str());
        if (ntdll) {
            std::string fnName = OBF("NtQueryInformationProcess");
            auto ntQuery = reinterpret_cast<NtQueryInformationProcessFn>(
                GetProcAddress(ntdll, fnName.c_str()));
            if (ntQuery) {
                DWORD_PTR debugPort = 0;
                if (ntQuery(GetCurrentProcess(), 7, &debugPort, sizeof(debugPort), nullptr) == 0 && debugPort != 0) {
                    detected = true;
                    break;
                }
                HANDLE debugObj = nullptr;
                if (ntQuery(GetCurrentProcess(), 30, &debugObj, sizeof(debugObj), nullptr) == 0 && debugObj != nullptr) {
                    detected = true;
                    break;
                }
                ULONG debugFlags = 1;
                if (ntQuery(GetCurrentProcess(), 31, &debugFlags, sizeof(debugFlags), nullptr) == 0 && debugFlags == 0) {
                    detected = true;
                    break;
                }
            }
        }

        CONTEXT ctx{};
        ctx.ContextFlags = CONTEXT_DEBUG_REGISTERS;
        if (GetThreadContext(GetCurrentThread(), &ctx)) {
            if (ctx.Dr0 != 0 || ctx.Dr1 != 0 || ctx.Dr2 != 0 || ctx.Dr3 != 0) {
                detected = true;
                break;
            }
        }
    } while (false);
    VMP_END();
    return detected;
}

VMP_NOINLINE bool CheckVMGuest() {
    VMP_BEGIN_ULTRA("Protect_CheckVMGuest");
    bool detected = false;
    do {
        // 1. CPUID hypervisor vendor check (excludes "Microsoft Hv" to avoid false positives on Win11 WSL2/VBS hosts)
        int cpuInfo[4]{};
        __cpuid(cpuInfo, 1);
        if ((cpuInfo[2] & (1 << 31)) != 0) {
            int hvInfo[4]{};
            __cpuid(hvInfo, 0x40000000);
            char vendor[13]{};
            std::memcpy(vendor + 0, &hvInfo[1], 4);
            std::memcpy(vendor + 4, &hvInfo[2], 4);
            std::memcpy(vendor + 8, &hvInfo[3], 4);
            std::string v(vendor);
            if (v == OBF("VMwareVMware") || v == OBF("VBoxVBoxVBox") || v == OBF("KVMKVMKVM") ||
                v == OBF("TCGTCGTCGTCG") || v == OBF("prl hyperv  ") || v == OBF("XenVMMXenVMM") ||
                v == OBF("bhyve bhyve ")) {
                detected = true;
                break;
            }
        }

        // 2. BIOS / System registry strings
        std::wstring biosKey = OBFW(L"HARDWARE\\DESCRIPTION\\System\\BIOS");
        HKEY hKey = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, biosKey.c_str(), 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
            const std::wstring vmKeys[] = {
                OBFW(L"vmware"), OBFW(L"virtualbox"), OBFW(L"vbox"),
                OBFW(L"qemu"), OBFW(L"bochs"), OBFW(L"parallels"), OBFW(L"xen")
            };
            const std::wstring valNames[] = {
                OBFW(L"SystemManufacturer"), OBFW(L"SystemProductName"), OBFW(L"BIOSVendor")
            };
            for (const auto& valName : valNames) {
                wchar_t buf[256]{};
                DWORD sz = sizeof(buf);
                if (RegQueryValueExW(hKey, valName.c_str(), nullptr, nullptr, reinterpret_cast<LPBYTE>(buf), &sz) == ERROR_SUCCESS) {
                    std::wstring lower = ToLowerW(buf);
                    for (const auto& needle : vmKeys) {
                        if (lower.find(needle) != std::wstring::npos) {
                            detected = true;
                            break;
                        }
                    }
                    if (detected) break;
                }
            }
            RegCloseKey(hKey);
        }
    } while (false);
    VMP_END();
    return detected;
}

VMP_NOINLINE bool ScanBlockedProcesses() {
    VMP_BEGIN_MUT("Protect_ScanProcs");
    bool detected = false;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        const std::wstring blockedProcs[] = {
            // HTTP Proxy / Packet Sniffers
            OBFW(L"fiddler"), OBFW(L"charles"), OBFW(L"mitmproxy"), OBFW(L"mitmdump"), OBFW(L"mitmweb"),
            OBFW(L"httpdebugger"), OBFW(L"wireshark"), OBFW(L"proxifier"), OBFW(L"burpsuite"),
            OBFW(L"reqable"), OBFW(L"httpanalyzer"), OBFW(L"proxyman"), OBFW(L"whistle"),
            // Debuggers / Unpackers / Memory Dumpers / RE tools
            OBFW(L"x64dbg"), OBFW(L"x32dbg"), OBFW(L"x96dbg"), OBFW(L"ollydbg"), OBFW(L"windbg"),
            OBFW(L"ida.exe"), OBFW(L"ida64.exe"), OBFW(L"idag"), OBFW(L"idaw"), OBFW(L"ghidra"),
            OBFW(L"cheatengine"), OBFW(L"processhacker"), OBFW(L"systeminformer"),
            OBFW(L"scylla"), OBFW(L"dnspy"), OBFW(L"pestudio"), OBFW(L"apimonitor"),
            OBFW(L"megadumper"), OBFW(L"extremedumper"), OBFW(L"ksdumper"), OBFW(L"importrec"),
            OBFW(L"pe-bear"), OBFW(L"detectiteasy"), OBFW(L"die.exe"), OBFW(L"procmon"),
            OBFW(L"frida"), OBFW(L"radare2"), OBFW(L"rizin"), OBFW(L"cutter"),
            OBFW(L"binaryninja"), OBFW(L"ilspy"), OBFW(L"dotpeek"), OBFW(L"titanhide"),
            OBFW(L"unipacker"), OBFW(L"qiling"), OBFW(L"speakeasy"), OBFW(L"dumpulator"),
            // VM Guest Agents
            OBFW(L"vboxservice"), OBFW(L"vboxtray"), OBFW(L"vmtoolsd"), OBFW(L"vmwaretray"),
            OBFW(L"vmwareuser"), OBFW(L"qemu-ga"), OBFW(L"prl_tools")
        };

        PROCESSENTRY32W pe{};
        pe.dwSize = sizeof(pe);
        if (Process32FirstW(snap, &pe)) {
            do {
                std::wstring exe = ToLowerW(pe.szExeFile);
                for (const auto& needle : blockedProcs) {
                    if (exe.find(needle) != std::wstring::npos) {
                        detected = true;
                        break;
                    }
                }
                if (detected) break;
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
    }
    VMP_END();
    return detected;
}

VMP_NOINLINE bool CheckLocalProxyOrSniffers() {
    VMP_BEGIN_ULTRA("Protect_CheckProxySniffers");
    bool detected = false;
    do {
        // 1. Check WinINet local debugging proxy (127.0.0.1 / localhost / common proxy ports)
        std::wstring inetKey = OBFW(L"Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings");
        HKEY hKey = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, inetKey.c_str(), 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
            DWORD proxyEnable = 0;
            DWORD sz = sizeof(proxyEnable);
            std::wstring valEnable = OBFW(L"ProxyEnable");
            if (RegQueryValueExW(hKey, valEnable.c_str(), nullptr, nullptr, reinterpret_cast<LPBYTE>(&proxyEnable), &sz) == ERROR_SUCCESS && proxyEnable == 1) {
                wchar_t pbuf[512]{};
                DWORD psz = sizeof(pbuf);
                std::wstring valServer = OBFW(L"ProxyServer");
                if (RegQueryValueExW(hKey, valServer.c_str(), nullptr, nullptr, reinterpret_cast<LPBYTE>(pbuf), &psz) == ERROR_SUCCESS) {
                    std::wstring ps = ToLowerW(pbuf);
                    const std::wstring localNeedles[] = {
                        OBFW(L"127.0.0.1"), OBFW(L"localhost"),
                        OBFW(L":8888"), OBFW(L":8080"), OBFW(L":8866"), OBFW(L":9090"), OBFW(L":9000")
                    };
                    for (const auto& n : localNeedles) {
                        if (ps.find(n) != std::wstring::npos) {
                            detected = true;
                            break;
                        }
                    }
                }
            }
            RegCloseKey(hKey);
            if (detected) break;
        }

        // 1b. Check local proxy environment variables
        const std::wstring proxyVars[] = { OBFW(L"HTTP_PROXY"), OBFW(L"HTTPS_PROXY"), OBFW(L"ALL_PROXY") };
        for (const auto& var : proxyVars) {
            wchar_t ebuf[512]{};
            DWORD n = GetEnvironmentVariableW(var.c_str(), ebuf, 512);
            if (n > 0 && n < 512) {
                std::wstring ev = ToLowerW(ebuf);
                if (ev.find(OBFW(L"127.0.0.1")) != std::wstring::npos ||
                    ev.find(OBFW(L"localhost")) != std::wstring::npos) {
                    detected = true;
                    break;
                }
            }
        }
        if (detected) break;

        // 2. Scan running processes (native-speed mutated routine)
        detected = ScanBlockedProcesses();
    } while (false);
    VMP_END();
    return detected;
}

[[noreturn]] VMP_NOINLINE void TerminateCompromised() {
    __fastfail(1);
}

} // namespace

VMP_NOINLINE bool IsEnvironmentCompromised() {
    VMP_BEGIN_ULTRA("Protect_IsCompromised");
    bool bad = CheckDebuggerAPIs() || CheckVMGuest() || CheckLocalProxyOrSniffers();
    VMP_END();
    return bad;
}

VMP_NOINLINE void HideCurrentThreadFromDebugger() {
    VMP_BEGIN_ULTRA("Protect_HideThread");
    std::wstring ntdllName = OBFW(L"ntdll.dll");
    HMODULE ntdll = GetModuleHandleW(ntdllName.c_str());
    if (ntdll) {
        std::string fnName = OBF("NtSetInformationThread");
        auto ntSet = reinterpret_cast<NtSetInformationThreadFn>(
            GetProcAddress(ntdll, fnName.c_str()));
        if (ntSet) {
            ntSet(GetCurrentThread(), 0x11, nullptr, 0);
        }
    }
    VMP_END();
}

VMP_NOINLINE void VerifyRuntimeIntegrity() {
    VMP_BEGIN_ULTRA("Protect_VerifyIntegrity");
    bool bad = false;
    if (VMP_IS_DEBUGGER() || !VMP_IS_VALID_CRC() || IsDebuggerPresent()) {
        bad = true;
    } else if (g_watchdogStarted.load(std::memory_order_acquire)) {
        uint64_t last = g_watchdogTick.load(std::memory_order_acquire);
        uint64_t now = GetTickCount64();
        if (last != 0 && now > last && (now - last) > 15000ULL) {
            // Watchdog thread was suspended or terminated by an attacker
            bad = true;
        }
    }
    VMP_END();
    if (bad) {
        TerminateCompromised();
    }
}

VMP_NOINLINE void StartWatchdog() {
    VMP_BEGIN_ULTRA("Protect_StartWatchdog");
    HideCurrentThreadFromDebugger();
    bool bad = IsEnvironmentCompromised();
    if (!bad) {
        g_watchdogTick.store(GetTickCount64(), std::memory_order_release);
        g_watchdogStarted.store(true, std::memory_order_release);
    }
    VMP_END();
    if (bad) {
        TerminateCompromised();
    }
    std::thread([]() {
        HideCurrentThreadFromDebugger();
        for (;;) {
            g_watchdogTick.store(GetTickCount64(), std::memory_order_release);
            if (IsEnvironmentCompromised()) {
                TerminateCompromised();
            }
            Sleep(2500);
        }
    }).detach();
}

} // namespace protect
