/*
 * Mosaic — AOT process interposes
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: process-level dyld interposes required by isolated Apple guests and
 *         signed-runner runtime-root bootstrap.
 * Changelog:
 * - 2026-08-31 — expose the staged iOS/iPadOS bundle through CFBundleGetMainBundle.
 * - 2026-08-29 — preserve mainline IOSurface capture and runtime-root hardening in slot runners.
 */

#include <CoreFoundation/CoreFoundation.h>
#include <IOSurface/IOSurfaceRef.h>
#include <dlfcn.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

extern void MosaicRegisterCreatedIOSurface(IOSurfaceRef surface);

typedef IOSurfaceRef (*MosaicNativeIOSurfaceCreate)(CFDictionaryRef properties);
typedef CFBundleRef (*MosaicNativeCFBundleGetMainBundle)(void);

static CFBundleRef gMosaicAOTGuestMainBundle;

static IOSurfaceRef MosaicAOTIOSurfaceCreate(CFDictionaryRef properties) {
    static MosaicNativeIOSurfaceCreate nativeCreate;
    if (nativeCreate == NULL) {
        nativeCreate = (MosaicNativeIOSurfaceCreate)dlsym(RTLD_NEXT, "IOSurfaceCreate");
    }
    if (nativeCreate == NULL || nativeCreate == MosaicAOTIOSurfaceCreate) {
        return NULL;
    }
    IOSurfaceRef surface = nativeCreate(properties);
    MosaicRegisterCreatedIOSurface(surface);
    return surface;
}

static CFBundleRef MosaicAOTCFBundleGetMainBundle(void) {
    if (gMosaicAOTGuestMainBundle != NULL) return gMosaicAOTGuestMainBundle;

    static MosaicNativeCFBundleGetMainBundle nativeGetMainBundle;
    if (nativeGetMainBundle == NULL) {
        nativeGetMainBundle =
            (MosaicNativeCFBundleGetMainBundle)dlsym(RTLD_NEXT, "CFBundleGetMainBundle");
    }
    if (nativeGetMainBundle == NULL ||
        nativeGetMainBundle == MosaicAOTCFBundleGetMainBundle) return NULL;
    return nativeGetMainBundle();
}

/// Installs a retained CoreFoundation view of the staged native app bundle.
/// Called after runner staging and before the guest image is dlopen'd, so no
/// guest thread can observe a partially-installed main-bundle context.
int MosaicAOTInstallGuestCFBundle(const char* bundlePath) {
    if (bundlePath == NULL || bundlePath[0] == '\0') return 0;
    CFStringRef path = CFStringCreateWithFileSystemRepresentation(
        kCFAllocatorDefault, bundlePath);
    if (path == NULL) return 0;
    CFURLRef url = CFURLCreateWithFileSystemPath(
        kCFAllocatorDefault, path, kCFURLPOSIXPathStyle, (Boolean)1);
    CFRelease(path);
    if (url == NULL) return 0;
    CFBundleRef bundle = CFBundleCreate(kCFAllocatorDefault, url);
    CFRelease(url);
    if (bundle == NULL) return 0;

    // A slot process handles one generation and exits authoritatively after the
    // guest terminates. Retaining the bundle for process lifetime avoids a
    // concurrent release race with guest CoreFoundation callers.
    gMosaicAOTGuestMainBundle = bundle;
    return 1;
}

// The extension executable sits directly inside MosaicAOTSlotN.appex. Derive
// that immutable signed bundle root before any guest image is loaded so the
// sandbox fast path can distinguish compatibility providers from guest code.
__attribute__((constructor))
static void MosaicInstallRunnerRuntimeRoot(void) {
    char executable[PATH_MAX];
    uint32_t capacity = (uint32_t)sizeof(executable);
    if (_NSGetExecutablePath(executable, &capacity) != 0) return;

    char resolved[PATH_MAX];
    const char* source = realpath(executable, resolved) != NULL ? resolved : executable;
    char root[PATH_MAX];
    size_t length = strnlen(source, sizeof(root) - 1);
    if (length == 0 || length >= sizeof(root)) return;
    memcpy(root, source, length);
    root[length] = '\0';
    char* slash = strrchr(root, '/');
    if (slash == NULL || slash == root) return;
    *slash = '\0';
    setenv("MOSAIC_SANDBOX_RUNTIME_ROOT", root, 1);
}

// dyld applies interpose records from the main image to later-loaded guest
// images and plugins. Keeping these records in the runner executable is
// required for direct framework imports to observe Mosaic's process contract.
#define MOSAIC_DYLD_INTERPOSE(replacement, replacee)                           \
    __attribute__((used)) static struct {                                      \
        const void* replacement;                                                \
        const void* replacee;                                                    \
    } mosaic_interpose_##replacee                                                \
        __attribute__((section("__DATA,__interpose"))) = {                     \
            (const void*)(unsigned long)&replacement,                           \
            (const void*)(unsigned long)&replacee                               \
        }

MOSAIC_DYLD_INTERPOSE(MosaicAOTIOSurfaceCreate, IOSurfaceCreate);
MOSAIC_DYLD_INTERPOSE(MosaicAOTCFBundleGetMainBundle, CFBundleGetMainBundle);
