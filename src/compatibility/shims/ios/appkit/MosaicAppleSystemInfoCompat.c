/*
 * Mosaic — minimal AppleSystemInfo compatibility surface.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <CoreFoundation/CoreFoundation.h>
#include <limits.h>
#include <stdint.h>
#include <sys/sysctl.h>

static uint64_t MosaicASIReadU64(const char* name) {
    uint64_t value = 0;
    size_t size = sizeof(value);
    if (sysctlbyname(name, &value, &size, NULL, 0) != 0) return 0;
    if (size == sizeof(uint32_t)) return (uint32_t)value;
    return size == sizeof(value) ? value : 0;
}

static CFStringRef MosaicASICopySysctlString(const char* name, CFStringRef fallback) {
    size_t size = 0;
    if (sysctlbyname(name, NULL, &size, NULL, 0) == 0 && size > 1 && size < 4096) {
        char buffer[4096] = {0};
        size_t capacity = sizeof(buffer);
        if (size < capacity && sysctlbyname(name, buffer, &capacity, NULL, 0) == 0) {
            CFStringRef value = CFStringCreateWithCString(kCFAllocatorDefault, buffer,
                                                          kCFStringEncodingUTF8);
            if (value != NULL) return value;
        }
    }
    return CFStringCreateCopy(kCFAllocatorDefault, fallback);
}

uint32_t ASI_BusSpeedInHz(void) {
    uint64_t value = MosaicASIReadU64("hw.busfrequency");
    return (uint32_t)(value > UINT32_MAX ? UINT32_MAX : value);
}

uint32_t ASI_CPUSpeedInHz(void) {
    uint64_t value = MosaicASIReadU64("hw.cpufrequency");
    return (uint32_t)(value > UINT32_MAX ? UINT32_MAX : value);
}

CFStringRef ASI_CopyComputerModelName(int localized) {
    (void)localized;
    return MosaicASICopySysctlString("hw.machine", CFSTR("iPad"));
}

CFStringRef ASI_CopyCurrentCPUDescription(void) {
    return CFStringCreateCopy(kCFAllocatorDefault, CFSTR("Apple Silicon"));
}

CFStringRef ASI_CopyFormattedSerialNumber(void) {
    return CFStringCreateCopy(kCFAllocatorDefault, CFSTR("MOSAIC-LOCAL"));
}

CFStringRef ASI_GetCurrentCPUDescriptionWithFormat(uint32_t format) {
    (void)format;
    return CFStringCreateCopy(kCFAllocatorDefault, CFSTR("Apple Silicon"));
}

int32_t ASI_NumberOfCPUs(void) {
    uint64_t value = MosaicASIReadU64("hw.ncpu");
    if (value == 0) value = MosaicASIReadU64("hw.logicalcpu");
    if (value == 0) value = 1;
    return (int32_t)(value > INT32_MAX ? INT32_MAX : value);
}

uint64_t ASI_PhysicalMemorySize(void) {
    return MosaicASIReadU64("hw.memsize");
}
