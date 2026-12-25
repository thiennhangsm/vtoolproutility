#pragma once

#if defined(_MSC_VER)
#define VMP_NOINLINE __declspec(noinline)
#else
#define VMP_NOINLINE __attribute__((noinline))
#endif

#ifdef USE_VMPROTECT_SDK
#include "VMProtectSDK.h"

#define VMP_BEGIN_ULTRA(name)  VMProtectBeginUltra(name)
#define VMP_BEGIN_VIRT(name)   VMProtectBeginVirtualization(name)
#define VMP_BEGIN_MUT(name)    VMProtectBeginMutation(name)
#define VMP_END()              VMProtectEnd()

#define VMP_IS_PROTECTED()     (VMProtectIsProtected() != 0)
#define VMP_IS_DEBUGGER()      (VMProtectIsDebuggerPresent(true) != 0)
#define VMP_IS_VM()            (VMProtectIsVirtualMachinePresent() != 0)
#define VMP_IS_VALID_CRC()     (VMProtectIsValidImageCRC() != 0)
#else
#define VMP_BEGIN_ULTRA(name)  ((void)0)
#define VMP_BEGIN_VIRT(name)   ((void)0)
#define VMP_BEGIN_MUT(name)    ((void)0)
#define VMP_END()              ((void)0)

#define VMP_IS_PROTECTED()     (true)
#define VMP_IS_DEBUGGER()      (false)
#define VMP_IS_VM()            (false)
#define VMP_IS_VALID_CRC()     (true)
#endif
