#pragma once

namespace protect {

/// Checks for debuggers, hardware breakpoints, image CRC tampering, VM guest environments, and traffic/proxy inspection tools.
bool IsEnvironmentCompromised();

/// Hides the calling thread from user-mode/kernel-mode debuggers via NtSetInformationThread.
void HideCurrentThreadFromDebugger();

/// Runs initial check and starts a background watchdog thread. Terminates process immediately if compromised.
void StartWatchdog();

/// Lightweight inline integrity + watchdog liveness verification. Terminates process if tampered or watchdog frozen.
void VerifyRuntimeIntegrity();

} // namespace protect
