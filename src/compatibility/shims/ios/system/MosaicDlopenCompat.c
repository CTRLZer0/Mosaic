/*
 * Mosaic — dlopen compatibility facade
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: iOS system SDK compatibility shim.
 * Changelog:
 * - 2026-08-28 — enforce strict per-guest dynamic-load boundaries before dyld.
 * - 2026-08-28 — resolve every Qt plugin eagerly to prevent lazy-binding crashes.
 * - 2026-08-28 — provide a no-device Navlib backend for FreeCAD's optional driver.
 * - 2026-08-27 — moved from the app-extension tree into the shared compatibility layer.
 */

#include <dlfcn.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "MosaicSandboxFastPath.h"

// Guest Mach-O images import dlopen from libSystem. Mosaic rewrites that
// dependency to MSys, so this small interposer is the reliable place to map
// macOS-only framework paths before they reach iOS dyld. The mapping is
// intentionally limited to OpenGL.framework; every other allowed call is
// delegated unchanged to libSystem through RTLD_NEXT.
typedef void* (*MosaicNativeDlopen)(const char*, int);
typedef const char* (*MosaicNativeDlerror)(void);

// FreeCAD loads 3DconnexionNavlib explicitly even when no 3D mouse is
// installed. The real framework is desktop-only, so expose the same C ABI
// with a successful, inert handle. This keeps the optional feature disabled
// without making FreeCAD show a modal startup error.
typedef uint64_t MosaicNavlibHandle;

__attribute__((visibility("default"), used))
long NlCreate(MosaicNavlibHandle* handle,
              const char* appName,
              const void* accessors,
              size_t accessorCount,
              const void* options) {
    (void)appName;
    (void)accessors;
    (void)accessorCount;
    (void)options;
    if (handle != NULL) {
        *handle = 1;
    }
    return 0;
}

__attribute__((visibility("default"), used))
long NlClose(MosaicNavlibHandle handle) {
    (void)handle;
    return 0;
}

__attribute__((visibility("default"), used))
long NlReadValue(MosaicNavlibHandle handle, const char* name, void* value) {
    (void)handle;
    (void)name;
    (void)value;
    return 130; // EOPNOTSUPP: no physical 3Dconnexion device is present.
}

__attribute__((visibility("default"), used))
long NlWriteValue(MosaicNavlibHandle handle, const char* name, const void* value) {
    (void)handle;
    (void)name;
    (void)value;
    return 0;
}

__attribute__((visibility("default"), used))
int NlGetType(const char* name) {
    (void)name;
    return -1; // unknown_type
}

__attribute__((visibility("default")))
void* dlopen(const char* path, int mode) {
    static MosaicNativeDlopen nativeDlopen;
    static MosaicNativeDlerror nativeDlerror;
    if (nativeDlopen == NULL) {
        nativeDlopen = (MosaicNativeDlopen)dlsym(RTLD_NEXT, "dlopen");
        nativeDlerror = (MosaicNativeDlerror)dlsym(RTLD_NEXT, "dlerror");
    }
    if (nativeDlopen == NULL) {
        return NULL;
    }

    const char* desktopOpenGLPath = "/System/Library/Frameworks/OpenGL.framework/OpenGL";
    const char* desktopNavlibPath = "/Library/Frameworks/3DconnexionNavlib.framework/3DconnexionNavlib";
    if (path != NULL && strcmp(path, desktopOpenGLPath) == 0) {
        const char* shimPath = getenv("MOSAIC_OPENGL_SHIM_PATH");
        void* handle = (shimPath != NULL && shimPath[0] != '\0')
            ? nativeDlopen(shimPath, mode | RTLD_GLOBAL)
            : nativeDlopen(NULL, mode | RTLD_GLOBAL);
        if (handle != NULL) {
            fprintf(stderr, "[MosaicSys] redirect OpenGL.framework -> %s\n",
                    shimPath != NULL && shimPath[0] != '\0' ? shimPath : "global shim");
            fflush(stderr);
            return handle;
        }
    }
    if (path != NULL && strcmp(path, desktopNavlibPath) == 0) {
        Dl_info info;
        memset(&info, 0, sizeof(info));
        // Load the already embedded MSys image by its own path. A handle
        // scoped to this image prevents dlsym from accidentally selecting
        // FreeCAD's wrapper symbols instead of these five Navlib exports.
        void* handle = dladdr((void*)&dlopen, &info) != 0 && info.dli_fname != NULL
            ? nativeDlopen(info.dli_fname, mode | RTLD_NOW | RTLD_GLOBAL)
            : NULL;
        if (handle != NULL) {
            fprintf(stderr, "[MosaicSys] redirect 3DconnexionNavlib -> inert backend\n");
            fflush(stderr);
            return handle;
        }
    }

    // These two desktop-only paths are virtualized above and never reach
    // dyld as requested. Apply the strict boundary check only to real loads;
    // otherwise the policy would reject the safe redirect before it runs.
    if (!mosaicSandboxFastPathAllowsDynamicLoad(path)) {
        errno = EPERM;
        fprintf(stderr, "[MosaicSandbox] denied dlopen outside guest boundary: %s\n",
                path != NULL ? path : "(null)");
        fflush(stderr);
        return NULL;
    }

    // Qt loads plugins with lazy/local handles. That is unsafe for desktop
    // plugins on iOS: two-level imports can retain a null lazy pointer even
    // after Mosaic has loaded a typed compatibility provider. Resolve every
    // Qt plugin against the global provider namespace while loading it, so a
    // missing symbol is reported by dlopen instead of crashing on first use.
    const int isQtPlugin = path != NULL && strstr(path, "/plugins/") != NULL;
    const int pluginMode = isQtPlugin
        ? (mode | RTLD_NOW | RTLD_GLOBAL)
        : mode;
    void* handle = nativeDlopen(path, pluginMode);
    if (handle == NULL && path != NULL &&
        (strstr(path, "/plugins/") != NULL ||
         strstr(path, "libQt6") != NULL)) {
        const char* reason = nativeDlerror != NULL ? nativeDlerror() : NULL;
        fprintf(stderr, "[MosaicSys] dlopen failed path=%s reason=%s\n",
                path, reason != NULL ? reason : "unknown");
        fflush(stderr);
    }
    return handle;
}
