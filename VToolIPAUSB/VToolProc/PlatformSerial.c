#include "PlatformSerial.h"

#include <IOKit/IOKitLib.h>
#include <CoreFoundation/CoreFoundation.h>
#include <string.h>

static char g_serial[64];

static int read_cf_string_or_data(CFTypeRef prop, char *out, size_t out_sz) {
    if (!prop || out_sz == 0) return 0;
    if (CFGetTypeID(prop) == CFStringGetTypeID()) {
        if (CFStringGetCString((CFStringRef)prop, out, (CFIndex)out_sz, kCFStringEncodingUTF8) && out[0] != '\0') {
            return 1;
        }
    } else if (CFGetTypeID(prop) == CFDataGetTypeID()) {
        CFIndex len = CFDataGetLength((CFDataRef)prop);
        if (len > 0 && len < (CFIndex)out_sz) {
            CFDataGetBytes((CFDataRef)prop, CFRangeMake(0, len), (UInt8 *)out);
            out[len] = '\0';
            if (out[0] != '\0') return 1;
        }
    }
    return 0;
}

const char *kratius_platform_serial_cstr(void) {
    g_serial[0] = '\0';
    io_service_t service =
        IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("IOPlatformExpertDevice"));
    if (service) {
        CFTypeRef prop = IORegistryEntryCreateCFProperty(
            service, CFSTR("IOPlatformSerialNumber"), kCFAllocatorDefault, 0);
        if (prop) {
            int ok = read_cf_string_or_data(prop, g_serial, sizeof(g_serial));
            CFRelease(prop);
            if (ok) {
                IOObjectRelease(service);
                return g_serial;
            }
        }
        CFTypeRef snData = IORegistryEntryCreateCFProperty(
            service, CFSTR("serial-number"), kCFAllocatorDefault, 0);
        IOObjectRelease(service);
        if (snData) {
            int ok = read_cf_string_or_data(snData, g_serial, sizeof(g_serial));
            CFRelease(snData);
            if (ok) return g_serial;
        }
    }

    const char *dtPaths[] = { "IODeviceTree:/", "IODeviceTree:/chosen" };
    for (int i = 0; i < 2; i++) {
        io_registry_entry_t entry = IORegistryEntryFromPath(kIOMainPortDefault, dtPaths[i]);
        if (!entry) continue;
        CFTypeRef prop = IORegistryEntryCreateCFProperty(entry, CFSTR("serial-number"), kCFAllocatorDefault, 0);
        if (!prop) {
            prop = IORegistryEntryCreateCFProperty(entry, CFSTR("IOPlatformSerialNumber"), kCFAllocatorDefault, 0);
        }
        IOObjectRelease(entry);
        if (prop) {
            int ok = read_cf_string_or_data(prop, g_serial, sizeof(g_serial));
            CFRelease(prop);
            if (ok) return g_serial;
        }
    }
    return g_serial;
}