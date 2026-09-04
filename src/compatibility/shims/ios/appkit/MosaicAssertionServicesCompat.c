/*
 * Mosaic — minimal AssertionServices compatibility surface.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * macOS clients retain the returned watchdog assertion as an opaque lifetime
 * token. iOS does not expose the desktop BKS watchdog service to third-party
 * processes, so preserve the ownership/lifetime contract with a CF token.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <sys/types.h>

CFTypeRef BKSWatchdogAssertionCreateForPID(CFAllocatorRef allocator, pid_t pid) {
    CFAllocatorRef a = allocator != NULL ? allocator : kCFAllocatorDefault;
    int value = (int)pid;
    CFNumberRef pidNumber = CFNumberCreate(a, kCFNumberIntType, &value);
    if (pidNumber == NULL) return NULL;

    const void* keys[] = { CFSTR("pid"), CFSTR("kind") };
    const void* values[] = { pidNumber, CFSTR("watchdog") };
    CFDictionaryRef token = CFDictionaryCreate(a, keys, values, 2,
                                                &kCFTypeDictionaryKeyCallBacks,
                                                &kCFTypeDictionaryValueCallBacks);
    CFRelease(pidNumber);
    return token;
}
