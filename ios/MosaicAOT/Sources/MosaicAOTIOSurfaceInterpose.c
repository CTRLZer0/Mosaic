/*
 * Mosaic — AOT IOSurface creation interpose
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: forwards Qt-created raster surfaces to the AppKit capture bridge.
 */

#include <IOSurface/IOSurfaceRef.h>
#include <dlfcn.h>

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
