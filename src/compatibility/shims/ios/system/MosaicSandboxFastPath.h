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
    // iOS may spell the same container path as /var/... or
    // /private/var/.... Treat only this kernel-level alias as equivalent;
    // all other path components remain subject to the exact boundary check.
    if (strncmp(path, "/private/", 8) == 0 && root[0] == '/') path += 8;
    if (strncmp(root, "/private/", 8) == 0 && path[0] == '/') root += 8;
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
    // Launchers commonly hand execve the already materialized executable
    // instead of a path reconstructed from the bundle root. The runner has
    // validated and exported this exact path before guest code starts; keep
    // that identity as an explicit, narrow allow-list entry.
    const char* executablePath = getenv("MOSAIC_GUEST_EXECUTABLE_PATH");
    if (executablePath != NULL && strcmp(path, executablePath) == 0) return 1;
    if (executablePath != NULL) {
        // The guest launcher may hand execve a sibling helper such as
        // Contents/Resources/bin/freecad. Derive the bundle boundary from
        // the runner-validated executable path instead of trusting a new
        // environment root supplied by guest code.
        const char* contents = strstr(executablePath, "/Contents/");
        if (contents != NULL) {
            const size_t bundleLength = (size_t)(contents - executablePath);
            if (bundleLength > 0 && strncmp(path, executablePath, bundleLength) == 0 &&
                (path[bundleLength] == '\0' || path[bundleLength] == '/')) {
                return 1;
            }
        }
    }
    const char* bundleRoot = getenv("MOSAIC_GUEST_BUNDLE_PATH");
    if (mosaicSandboxFastPathWithin(path, bundleRoot)) return 1;

    // Optional immutable runtime root for Mosaic-owned helper images. It is
    // deliberately separate from guest data/cache roots: writable guest data
    // must never become executable merely because it lives in the container.
    const char* runtimeRoot = getenv("MOSAIC_SANDBOX_RUNTIME_ROOT");
    return mosaicSandboxFastPathWithin(path, runtimeRoot);
}

static inline int mosaicSandboxFastPathAllowsDynamicLoad(const char* path) {
    if (mosaicSandboxFastPathDisabled() || path == NULL) return 1;
    if (mosaicSandboxFastPathHasTraversal(path)) return 0;
    if (mosaicSandboxFastPathIsDyldRelative(path)) return 1;
    if (path[0] != '/') return 0;
    return mosaicSandboxFastPathGuestExecutable(path) ||
           mosaicSandboxFastPathSystemReadable(path);
}

static inline int mosaicSandboxFastPathAllowsExec(const char* path) {
    if (mosaicSandboxFastPathDisabled()) return 1;
    return mosaicSandboxFastPathGuestExecutable(path);
}

#endif  // MOSAIC_SANDBOX_FAST_PATH_H
