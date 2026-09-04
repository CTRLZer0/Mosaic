/*
 * Mosaic — macOS SoftLinking.framework compatibility surface.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */

#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char* primaryPath;
    const char* alternatePath;
    const void* reserved;
} MosaicSoftLinkDescriptor;

__attribute__((visibility("default")))
void* _sl_dlopen(const MosaicSoftLinkDescriptor* descriptor, char** errorOut) {
    if (errorOut != NULL) *errorOut = NULL;
    if (descriptor == NULL) return NULL;

    const char* paths[] = {descriptor->primaryPath, descriptor->alternatePath};
    for (size_t index = 0; index < sizeof(paths) / sizeof(paths[0]); ++index) {
        if (paths[index] == NULL || paths[index][0] == '\0') continue;
        dlerror();
        void* handle = dlopen(paths[index], RTLD_LAZY | RTLD_LOCAL);
        if (handle != NULL) return handle;
    }

    if (errorOut != NULL) {
        const char* reason = dlerror();
        if (reason != NULL) *errorOut = strdup(reason);
    }
    return NULL;
}
