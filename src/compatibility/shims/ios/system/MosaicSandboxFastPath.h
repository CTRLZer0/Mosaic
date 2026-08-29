/*
 * Mosaic — guest sandbox fast-path helpers.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: allocation-free C path checks used by libSystem interposers.
 * Changelog:
 * - 2026-08-28: initial strict-by-default dynamic-load and exec policy.
 */
#ifndef MOSAIC_SANDBOX_FAST_PATH_H
#define MOSAIC_SANDBOX_FAST_PATH_H

#include <stdlib.h>
#include <string.h>

static inline int mosaicSandboxFastPathDisabled(void) {
    const char* value = getenv("MOSAIC_SANDBOX_ENABLED");
    return value != NULL &&
           (strcmp(value, "0") == 0 || strcmp(value, "false") == 0 ||
            strcmp(value, "off") == 0);
}

static inline int mosaicSandboxFastPathHasTraversal(const char* path) {
    if (path == NULL) return 0;
    const char* cursor = path;
    while (*cursor != '\0') {
        while (*cursor == '/') cursor++;
        const char* component = cursor;
        while (*cursor != '\0' && *cursor != '/') cursor++;
        if ((cursor - component) == 2 && component[0] == '.' && component[1] == '.') {
            return 1;
        }
    }
    return 0;
}

static inline int mosaicSandboxFastPathWithin(const char* path, const char* root) {
    if (path == NULL || root == NULL || path[0] == '\0' || root[0] == '\0') return 0;
    // iOS commonly exposes the same container through both `/var/...` and
    // its canonical `/private/var/...` spelling. Environment values supplied
    // by Foundation use the former while libc/execve can report the latter;
    // compare the normalized spellings so the boundary does not reject a
    // path that is still inside the exact same guest container.
    if (strncmp(path, "/private/", 9) == 0) path += 8;
    if (strncmp(root, "/private/", 9) == 0) root += 8;
    const size_t rootLength = strlen(root);
    if (strncmp(path, root, rootLength) != 0) return 0;
    if (rootLength == 1 && root[0] == '/') return 1;
    return path[rootLength] == '\0' || path[rootLength] == '/';
}

static inline int mosaicSandboxFastPathIsDyldRelative(const char* path) {
    return path != NULL &&
           (strncmp(path, "@rpath/", 7) == 0 ||
            strncmp(path, "@loader_path/", 13) == 0 ||
            strncmp(path, "@executable_path/", 17) == 0);
}

static inline int mosaicSandboxFastPathSystemReadable(const char* path) {
    return mosaicSandboxFastPathWithin(path, "/System/Library") ||
           mosaicSandboxFastPathWithin(path, "/usr/lib");
}

static inline int mosaicSandboxFastPathGuestExecutable(const char* path) {
    if (path == NULL || path[0] != '/' || mosaicSandboxFastPathHasTraversal(path)) return 0;
    const char* bundleRoot = getenv("MOSAIC_GUEST_BUNDLE_PATH");
    if (mosaicSandboxFastPathWithin(path, bundleRoot)) return 1;

    // Optional immutable runtime root for Mosaic-owned helper images. It is
    // deliberately separate from guest data/cache roots: writable guest data
    // must never become executable merely because it lives in the container.
    const char* runtimeRoot = getenv("MOSAIC_SANDBOX_RUNTIME_ROOT");
    return mosaicSandboxFastPathWithin(path, runtimeRoot);
}

static inline int mosaicSandboxFastPathRunnerFramework(const char* path) {
    if (path == NULL || path[0] != '/' || mosaicSandboxFastPathHasTraversal(path)) return 0;
    const char* frameworksRoot = getenv("MOSAIC_RUNNER_FRAMEWORKS_PATH");
    return mosaicSandboxFastPathWithin(path, frameworksRoot);
}

static inline int mosaicSandboxFastPathAllowsDynamicLoad(const char* path) {
    if (mosaicSandboxFastPathDisabled() || path == NULL) return 1;
    if (mosaicSandboxFastPathHasTraversal(path)) return 0;
    if (mosaicSandboxFastPathIsDyldRelative(path)) return 1;
    if (path[0] != '/') return 0;
    return mosaicSandboxFastPathGuestExecutable(path) ||
           mosaicSandboxFastPathRunnerFramework(path) ||
           mosaicSandboxFastPathSystemReadable(path);
}

static inline int mosaicSandboxFastPathAllowsExec(const char* path) {
    if (mosaicSandboxFastPathDisabled()) return 1;
    return mosaicSandboxFastPathGuestExecutable(path);
}

#endif  // MOSAIC_SANDBOX_FAST_PATH_H
