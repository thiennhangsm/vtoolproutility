#include "ToolRunner.h"

#include "WinUtil.h"

#include <chrono>
#include <thread>

namespace Tool {

std::wstring Run(const std::wstring& exe, const std::wstring& args, int timeoutMs, const std::wstring* cwd) {
    if (!WinUtil::FileExists(exe)) return {};

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE outRead = nullptr, outWrite = nullptr;
    HANDLE errRead = nullptr, errWrite = nullptr;
    if (!CreatePipe(&outRead, &outWrite, &sa, 0) || !CreatePipe(&errRead, &errWrite, &sa, 0)) return {};

    SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(errRead, HANDLE_FLAG_INHERIT, 0);

    std::wstring cmd = L"\"" + exe + L"\" " + args;
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(L'\0');

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = outWrite;
    si.hStdError = errWrite;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    PROCESS_INFORMATION pi{};
    const wchar_t* workDir = cwd && !cwd->empty() ? cwd->c_str() : nullptr;
    if (!CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, workDir, &si, &pi)) {
        CloseHandle(outRead);
        CloseHandle(outWrite);
        CloseHandle(errRead);
        CloseHandle(errWrite);
        return {};
    }

    CloseHandle(outWrite);
    CloseHandle(errWrite);

    std::wstring output;
    auto appendPipe = [&](HANDLE pipe) {
        char buf[4096];
        DWORD read = 0;
        for (;;) {
            if (!ReadFile(pipe, buf, sizeof(buf), &read, nullptr) || read == 0) break;
            const int wlen = MultiByteToWideChar(CP_UTF8, 0, buf, static_cast<int>(read), nullptr, 0);
            if (wlen <= 0) continue;
            std::wstring chunk(static_cast<size_t>(wlen), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, buf, static_cast<int>(read), chunk.data(), wlen);
            output += chunk;
            if (!output.empty() && output.back() != L'\n') output += L'\n';
        }
    };

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    bool timedOut = false;
    while (WaitForSingleObject(pi.hProcess, 0) == WAIT_TIMEOUT) {
        appendPipe(outRead);
        appendPipe(errRead);
        if (std::chrono::steady_clock::now() > deadline) {
            timedOut = true;
            TerminateProcess(pi.hProcess, 1);
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
    appendPipe(outRead);
    appendPipe(errRead);

    if (!timedOut) WaitForSingleObject(pi.hProcess, 2000);

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(outRead);
    CloseHandle(errRead);
    return WinUtil::Trim(output);
}

} // namespace Tool