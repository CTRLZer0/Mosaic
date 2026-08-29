/*
 * Mosaic — AOT IOSurface creation interpose
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: forwards Qt-created raster surfaces to the AppKit capture bridge and
 *         establishes the signed runner runtime root before guest loading.
 * Changelog:
 * - 2026-08-29 — preserve mainline IOSurface capture and runtime-root hardening in slot runners.
 */

#include <IOSurface/IOSurfaceRef.h>
#include <dlfcn.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

extern void MosaicRegisterCreatedIOSurface(IOSurfaceRef surface);

typedef IOSurfaceRef (*MosaicNativeIOSurfaceCreate)(CFDictionaryRef properties);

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

// dyld applies interpose records from the main image to later-loaded Qt
// plugins. The same record in a dependent framework is not sufficient for
// libqcocoa's direct IOSurface imports on iOS.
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
