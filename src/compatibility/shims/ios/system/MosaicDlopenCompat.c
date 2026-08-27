/*
 * Mosaic — dlopen compatibility facade
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: iOS system SDK compatibility shim.
 * Changelog: 2026-08-27 — moved from the app-extension tree into the shared compatibility layer.
 */

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Guest Mach-O images import dlopen from libSystem. Mosaic rewrites that
// dependency to MSys, so this small interposer is the reliable place to map
// macOS-only framework paths before they reach iOS dyld. The mapping is
// intentionally limited to OpenGL.framework; every other call is delegated
// unchanged to libSystem through RTLD_NEXT.
typedef void* (*MosaicNativeDlopen)(const char*, int);

__attribute__((visibility("default")))
void* dlopen(const char* path, int mode) {
    static MosaicNativeDlopen nativeDlopen;
    if (nativeDlopen == NULL) {
        nativeDlopen = (MosaicNativeDlopen)dlsym(RTLD_NEXT, "dlopen");
    }
    if (nativeDlopen == NULL) {
        return NULL;
    }

    const char* desktopOpenGLPath = "/System/Library/Frameworks/OpenGL.framework/OpenGL";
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
    return nativeDlopen(path, mode);
}
