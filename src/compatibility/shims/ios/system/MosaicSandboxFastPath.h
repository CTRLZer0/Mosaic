/*
 * Mosaic — guest sandbox fast-path helpers.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: low-overhead C path checks used by libSystem interposers.
 * Changelog:
 * - 2026-09-03: resolve in-bundle @rpath/@executable_path dlopen strings against the guest bundle layout.
 * - 2026-09-01: allow canonical in-boundary absolute paths containing `..` while still rejecting escapes.
 * - 2026-08-29: canonicalize executable/load boundaries to close symlink escapes.
 * - 2026-08-29: deny unconstrained @rpath dlopen by default; keep an explicit compatibility opt-in.
 * - 2026-08-28: initial strict-by-default dynamic-load and exec policy.
 */
#ifndef MOSAIC_SANDBOX_FAST_PATH_H
#define MOSAIC_SANDBOX_FAST_PATH_H

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static inline int mosaicSandboxFastPathFalseValue(const char* value) {
    return value != NULL &&
           (strcmp(value, "0") == 0 || strcmp(value, "false") == 0 ||
            strcmp(value, "off") == 0 || strcmp(value, "no") == 0);
}

static inline int mosaicSandboxFastPathTrueValue(const char* value) {
    return value != NULL &&
           (strcmp(value, "1") == 0 || strcmp(value, "true") == 0 ||
            strcmp(value, "on") == 0 || strcmp(value, "yes") == 0);
}

static inline int mosaicSandboxFastPathDisabled(void) {
    return mosaicSandboxFastPathFalseValue(getenv("MOSAIC_SANDBOX_ENABLED"));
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
    // `/private/var/...`. This lexical helper is still useful as a cheap first
    // rejection; security-sensitive absolute paths are canonicalized below.
    if (strncmp(path, "/private/", 9) == 0) path += 8;
    if (strncmp(root, "/private/", 9) == 0) root += 8;
    const size_t rootLength = strlen(root);
    if (strncmp(path, root, rootLength) != 0) return 0;
    if (rootLength == 1 && root[0] == '/') return 1;
    return path[rootLength] == '\0' || path[rootLength] == '/';
}

static inline int mosaicSandboxFastPathCanonicalWithin(const char* path, const char* root) {
    if (path == NULL || root == NULL || path[0] != '/' || root[0] != '/') return 0;
    if (!mosaicSandboxFastPathWithin(path, root)) {
        return 0;
    }

    // `dlopen` and `execve` are cold operations compared with normal guest I/O,
    // so paying for realpath here is preferable to accepting a symlink or a
    // normalized `..` escape. Absolute paths such as Contents/MacOS/../Frameworks
    // are valid when their canonical target remains inside the same boundary.
    char canonicalPath[PATH_MAX];
    char canonicalRoot[PATH_MAX];
    if (realpath(path, canonicalPath) == NULL ||
        realpath(root, canonicalRoot) == NULL) {
        return 0; // fail closed when an absolute target cannot be resolved
    }
    return mosaicSandboxFastPathWithin(canonicalPath, canonicalRoot);
}

static inline int mosaicSandboxFastPathIsLoaderRelative(const char* path) {
    return path != NULL &&
           (strncmp(path, "@loader_path/", 13) == 0 ||
            strncmp(path, "@executable_path/", 17) == 0);
}

static inline int mosaicSandboxFastPathIsRPathRelative(const char* path) {
    return path != NULL && strncmp(path, "@rpath/", 7) == 0;
}

// @rpath and @executable_path dlopen strings are anchored by dyld to the
// image that issued the loader call. Inside a guest that image is the Mosaic
// shim, not the guest binary, so dyld would expand these anchors against the
// runner appex and never find guest libraries. Guests prepared by Mosaic keep
// the standard macOS bundle layout, so the anchors resolve to these roots
// inside MOSAIC_GUEST_BUNDLE_PATH. Resolution only succeeds when the candidate
// canonicalizes inside the guest bundle: desktop apps such as Xcode call
// dlopen("@rpath/Frameworks/...") on their startup path and the shim can then
// hand dyld an absolute in-bundle path without any global compatibility
// opt-in.
static inline int mosaicSandboxResolveGuestRelativePath(const char* path,
                                                        char* resolved,
                                                        size_t resolvedSize) {
    if (path == NULL || resolved == NULL || resolvedSize == 0) return 0;
    const char* rest = NULL;
    if (strncmp(path, "@rpath/", 7) == 0) {
        rest = path + 7;
    } else if (strncmp(path, "@executable_path/", 17) == 0) {
        rest = path + 17;
    } else {
        return 0;
    }
    if (rest[0] == '\0') return 0;
    const char* bundleRoot = getenv("MOSAIC_GUEST_BUNDLE_PATH");
    if (bundleRoot == NULL || bundleRoot[0] != '/') return 0;

    if (strncmp(path, "@executable_path/", 17) == 0) {
        // Anchor to the directory of the prepared guest executable. The
        // runner exposes it explicitly; fall back to the standard layout.
        char executableDirectory[PATH_MAX];
        const char* executablePath = getenv("MOSAIC_GUEST_EXECUTABLE_PATH");
        if (executablePath != NULL && executablePath[0] == '/') {
            const char* lastSlash = strrchr(executablePath, '/');
            size_t length = lastSlash != NULL
                ? (size_t)(lastSlash - executablePath)
                : strlen(executablePath);
            if (length == 0 || length >= sizeof(executableDirectory)) return 0;
            memcpy(executableDirectory, executablePath, length);
            executableDirectory[length] = '\0';
        } else {
            snprintf(executableDirectory, sizeof(executableDirectory), "%s/Contents/MacOS", bundleRoot);
        }
        const int count = snprintf(resolved, resolvedSize, "%s/%s",
                                   executableDirectory, rest);
        if (count <= 0 || (size_t)count >= resolvedSize) return 0;
        return mosaicSandboxFastPathCanonicalWithin(resolved, bundleRoot);
    }

    static const char* const rpathBundleRoots[] = {
        "Contents/Frameworks",
        "Contents/SharedFrameworks",
        "Contents/PlugIns",
        "Contents",
    };
    for (size_t index = 0;
         index < sizeof(rpathBundleRoots) / sizeof(rpathBundleRoots[0]);
         ++index) {
        const int count = snprintf(resolved, resolvedSize, "%s/%s/%s",
                                   bundleRoot, rpathBundleRoots[index], rest);
        if (count <= 0 || (size_t)count >= resolvedSize) continue;
        if (mosaicSandboxFastPathCanonicalWithin(resolved, bundleRoot)) {
            return 1;
        }
    }
    return 0;
}

static inline int mosaicSandboxFastPathRPathWithinGuestBundle(const char* path) {
    char resolved[PATH_MAX];
    return mosaicSandboxResolveGuestRelativePath(path, resolved, sizeof(resolved));
}

static inline int mosaicSandboxFastPathAllowsRPathCompatibility(void) {
    // @rpath resolution follows LC_RPATH entries controlled by the guest image.
    // Strict mode therefore rejects explicit @rpath dlopen calls unless the user
    // opted into compatibility. Normal Mach-O dependency resolution is unaffected.
    return mosaicSandboxFastPathTrueValue(getenv("MOSAIC_SANDBOX_ALLOW_RPATH_DLOPEN"));
}

static inline int mosaicSandboxFastPathSystemReadable(const char* path) {
    return mosaicSandboxFastPathCanonicalWithin(path, "/System/Library") ||
           mosaicSandboxFastPathCanonicalWithin(path, "/usr/lib");
}

static inline int mosaicSandboxFastPathGuestExecutable(const char* path) {
    if (path == NULL || path[0] != '/') return 0;
    const char* bundleRoot = getenv("MOSAIC_GUEST_BUNDLE_PATH");
    if (mosaicSandboxFastPathCanonicalWithin(path, bundleRoot)) return 1;

    // Optional immutable runtime root for Mosaic-owned helper images. It is
    // deliberately separate from guest data/cache roots: writable guest data
    // must never become executable merely because it lives in the container.
    const char* runtimeRoot = getenv("MOSAIC_SANDBOX_RUNTIME_ROOT");
    return mosaicSandboxFastPathCanonicalWithin(path, runtimeRoot);
}

static inline int mosaicSandboxFastPathRunnerFramework(const char* path) {
    if (path == NULL || path[0] != '/') return 0;
    const char* frameworksRoot = getenv("MOSAIC_RUNNER_FRAMEWORKS_PATH");
    return mosaicSandboxFastPathCanonicalWithin(path, frameworksRoot);
}

static inline int mosaicSandboxFastPathAllowsDynamicLoad(const char* path) {
    if (mosaicSandboxFastPathDisabled() || path == NULL) return 1;

    // Absolute paths can safely contain normalization components: the
    // canonical boundary checks below prove the final object is still inside a
    // permitted root and also reject symlink escapes. Loader-relative strings
    // cannot be canonicalized here because their anchor belongs to dyld, so
    // keep the strict traversal rejection for those forms.
    if (path[0] == '/') {
        return mosaicSandboxFastPathGuestExecutable(path) ||
               mosaicSandboxFastPathRunnerFramework(path) ||
               mosaicSandboxFastPathSystemReadable(path);
    }
    if (mosaicSandboxFastPathHasTraversal(path)) return 0;
    if (mosaicSandboxFastPathIsLoaderRelative(path)) return 1;
    if (mosaicSandboxFastPathIsRPathRelative(path)) {
        return mosaicSandboxFastPathRPathWithinGuestBundle(path) ||
               mosaicSandboxFastPathAllowsRPathCompatibility();
    }
    return 0;
}

static inline int mosaicSandboxFastPathAllowsExec(const char* path) {
    if (mosaicSandboxFastPathDisabled()) return 1;
    return mosaicSandboxFastPathGuestExecutable(path);
}

#endif  // MOSAIC_SANDBOX_FAST_PATH_H
