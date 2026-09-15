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

#include <dlfcn.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "MosaicSandboxRuntimeConfig.h"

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

enum {
    MOSAIC_SANDBOX_MODE_DISABLED = 0,
    MOSAIC_SANDBOX_MODE_AUDIT = 1,
    MOSAIC_SANDBOX_MODE_COMPATIBLE = 2,
    MOSAIC_SANDBOX_MODE_STRICT = 3,
};

static inline int mosaicSandboxFastPathMode(void) {
    // The legacy enable bit is the authoritative emergency/developer override.
    // A stale mode string can therefore never turn the policy back on.
    if (mosaicSandboxFastPathFalseValue(mosaicSandboxConfigValue("MOSAIC_SANDBOX_ENABLED"))) {
        return MOSAIC_SANDBOX_MODE_DISABLED;
    }
    const char* mode = mosaicSandboxConfigValue("MOSAIC_SANDBOX_MODE");
    if (mode == NULL || mode[0] == '\0' || strcmp(mode, "strict") == 0) {
        return MOSAIC_SANDBOX_MODE_STRICT;
    }
    if (strcmp(mode, "compatible") == 0 || strcmp(mode, "compat") == 0) {
        return MOSAIC_SANDBOX_MODE_COMPATIBLE;
    }
    if (strcmp(mode, "audit") == 0) return MOSAIC_SANDBOX_MODE_AUDIT;
    if (strcmp(mode, "disabled") == 0 || strcmp(mode, "off") == 0) {
        return MOSAIC_SANDBOX_MODE_DISABLED;
    }
    return MOSAIC_SANDBOX_MODE_STRICT;
}

static inline int mosaicSandboxFastPathDisabled(void) {
    return mosaicSandboxFastPathMode() == MOSAIC_SANDBOX_MODE_DISABLED;
}

static inline int mosaicSandboxFastPathAuditOnly(void) {
    return mosaicSandboxFastPathMode() == MOSAIC_SANDBOX_MODE_AUDIT;
}

static inline int mosaicSandboxFastPathCompatibilityMode(void) {
    const int mode = mosaicSandboxFastPathMode();
    return mode == MOSAIC_SANDBOX_MODE_COMPATIBLE ||
           mode == MOSAIC_SANDBOX_MODE_AUDIT;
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

static inline const char* mosaicSandboxFastPathDarwinAlias(const char* path) {
    if (path == NULL) return NULL;
    static const char* const aliases[] = {"/private/var", "/private/tmp", "/private/etc"};
    for (size_t index = 0; index < sizeof(aliases) / sizeof(aliases[0]); ++index) {
        const char* alias = aliases[index];
        const size_t length = strlen(alias);
        if (strcmp(path, alias) == 0) return path + 8;
        char prefix[32];
        if (length + 2 > sizeof(prefix)) continue;
        memcpy(prefix, alias, length);
        prefix[length] = '/';
        prefix[length + 1] = '\0';
        if (strncmp(path, prefix, length + 1) == 0) return path + 8;
    }
    return path;
}

static inline int mosaicSandboxFastPathWithin(const char* path, const char* root) {
    if (path == NULL || root == NULL || path[0] == '\0' || root[0] == '\0') return 0;
    path = mosaicSandboxFastPathDarwinAlias(path);
    root = mosaicSandboxFastPathDarwinAlias(root);
    if (strcmp(path, root) == 0) return 1;

    size_t rootLength = strlen(root);
    while (rootLength > 1 && root[rootLength - 1] == '/') --rootLength;
    if (rootLength == 1 && root[0] == '/') return strncmp(path, "/", 1) == 0;
    if (rootLength + 2 > PATH_MAX) return 0;
    char prefix[PATH_MAX];
    memcpy(prefix, root, rootLength);
    prefix[rootLength] = '/';
    prefix[rootLength + 1] = '\0';
    return strncmp(path, prefix, rootLength + 1) == 0;
}

typedef char* (*MosaicSandboxNativeRealpathFn)(const char*, char*);
typedef int (*MosaicSandboxNativeLstatFn)(const char*, struct stat*);

static inline MosaicSandboxNativeRealpathFn mosaicSandboxFastPathNativeRealpath(void) {
    static MosaicSandboxNativeRealpathFn fn;
    if (fn == NULL) fn = (MosaicSandboxNativeRealpathFn)dlsym(RTLD_NEXT, "realpath");
    return fn;
}

static inline MosaicSandboxNativeLstatFn mosaicSandboxFastPathNativeLstat(void) {
    static MosaicSandboxNativeLstatFn fn;
    if (fn == NULL) fn = (MosaicSandboxNativeLstatFn)dlsym(RTLD_NEXT, "lstat");
    return fn;
}

static inline int mosaicSandboxFastPathCanonicalWithin(const char* path, const char* root) {
    if (path == NULL || root == NULL || path[0] != '/' || root[0] != '/') return 0;
    if (!mosaicSandboxFastPathWithin(path, root)) return 0;

    // Never call the interposed realpath() from the sandbox itself: PathCompat
    // also exports that symbol and recursive policy evaluation would otherwise
    // be possible. Resolve libc's implementation behind this image explicitly.
    MosaicSandboxNativeRealpathFn realpathFn = mosaicSandboxFastPathNativeRealpath();
    if (realpathFn == NULL) return 0;
    char canonicalPath[PATH_MAX];
    char canonicalRoot[PATH_MAX];
    if (realpathFn(path, canonicalPath) == NULL ||
        realpathFn(root, canonicalRoot) == NULL) {
        return 0; // fail closed when an absolute target cannot be resolved
    }
    return mosaicSandboxFastPathWithin(canonicalPath, canonicalRoot);
}

static inline int mosaicSandboxFastPathCanonicalWithinRootList(const char* path,
                                                               const char* roots) {
    if (path == NULL || roots == NULL || roots[0] == '\0') return 0;
    const char* cursor = roots;
    while (*cursor != '\0') {
        const char* separator = strchr(cursor, ':');
        const size_t length = separator != NULL
            ? (size_t)(separator - cursor)
            : strlen(cursor);
        if (length > 0 && length < PATH_MAX) {
            char root[PATH_MAX];
            memcpy(root, cursor, length);
            root[length] = '\0';
            if (root[0] == '/' && mosaicSandboxFastPathCanonicalWithin(path, root)) return 1;
        }
        if (separator == NULL) break;
        cursor = separator + 1;
    }
    return 0;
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
    const char* bundleRoot = mosaicSandboxConfigValue("MOSAIC_GUEST_BUNDLE_PATH");
    if (bundleRoot == NULL || bundleRoot[0] != '/') return 0;

    if (strncmp(path, "@executable_path/", 17) == 0) {
        // Anchor to the directory of the prepared guest executable. The
        // runner exposes it explicitly; fall back to the standard layout.
        char executableDirectory[PATH_MAX];
        char executablePath[PATH_MAX];
        if (mosaicRuntimeCopyGuestExecutablePath(executablePath, sizeof(executablePath)) &&
            executablePath[0] == '/') {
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

static inline int mosaicSandboxResolveKnownRelativeLoad(const char* path,
                                                        char* resolved,
                                                        size_t resolvedSize) {
    if (path == NULL || resolved == NULL || resolvedSize == 0 ||
        path[0] == '\0' || path[0] == '/' || path[0] == '@' ||
        mosaicSandboxFastPathHasTraversal(path)) {
        return 0;
    }

    const char* bundleRoot = mosaicSandboxConfigValue("MOSAIC_GUEST_BUNDLE_PATH");
    static const char* const bundleSearchRoots[] = {
        "Contents/Frameworks",
        "Contents/SharedFrameworks",
        "Contents/PlugIns",
        "Contents/MacOS",
    };
    if (bundleRoot != NULL && bundleRoot[0] == '/') {
        for (size_t index = 0;
             index < sizeof(bundleSearchRoots) / sizeof(bundleSearchRoots[0]);
             ++index) {
            char root[PATH_MAX];
            const int rootCount = snprintf(root, sizeof(root), "%s/%s",
                                           bundleRoot, bundleSearchRoots[index]);
            if (rootCount <= 0 || (size_t)rootCount >= sizeof(root)) continue;
            const int count = snprintf(resolved, resolvedSize, "%s/%s", root, path);
            if (count <= 0 || (size_t)count >= resolvedSize) continue;
            if (mosaicSandboxFastPathCanonicalWithin(resolved, root)) return 1;
        }
    }

    const char* runnerFrameworks = mosaicSandboxConfigValue("MOSAIC_RUNNER_FRAMEWORKS_PATH");
    if (runnerFrameworks != NULL && runnerFrameworks[0] == '/') {
        const int count = snprintf(resolved, resolvedSize, "%s/%s", runnerFrameworks, path);
        if (count > 0 && (size_t)count < resolvedSize &&
            mosaicSandboxFastPathCanonicalWithin(resolved, runnerFrameworks)) {
            return 1;
        }
    }

    const int systemCount = snprintf(resolved, resolvedSize, "/usr/lib/%s", path);
    if (systemCount > 0 && (size_t)systemCount < resolvedSize &&
        mosaicSandboxFastPathCanonicalWithin(resolved, "/usr/lib")) {
        return 1;
    }

    if (mosaicSandboxFastPathCompatibilityMode()) {
        const char* roots = mosaicSandboxConfigValue("MOSAIC_SANDBOX_EXTRA_EXEC_ROOTS");
        if (roots != NULL && roots[0] != '\0') {
            const char* cursor = roots;
            while (*cursor != '\0') {
                const char* separator = strchr(cursor, ':');
                const size_t length = separator != NULL
                    ? (size_t)(separator - cursor) : strlen(cursor);
                if (length > 0 && length < PATH_MAX) {
                    char root[PATH_MAX];
                    memcpy(root, cursor, length);
                    root[length] = '\0';
                    const int count = snprintf(resolved, resolvedSize, "%s/%s", root, path);
                    if (count > 0 && (size_t)count < resolvedSize &&
                        mosaicSandboxFastPathCanonicalWithin(resolved, root)) {
                        return 1;
                    }
                }
                if (separator == NULL) break;
                cursor = separator + 1;
            }
        }
    }
    return 0;
}

static inline int mosaicSandboxFastPathAllowsRPathCompatibility(void) {
    // @rpath resolution follows LC_RPATH entries controlled by the guest image.
    // Strict mode therefore rejects explicit @rpath dlopen calls unless the user
    // opted into compatibility. Normal Mach-O dependency resolution is unaffected.
    return mosaicSandboxFastPathTrueValue(mosaicSandboxConfigValue("MOSAIC_SANDBOX_ALLOW_RPATH_DLOPEN"));
}

static inline int mosaicSandboxFastPathSystemReadable(const char* path) {
    return mosaicSandboxFastPathCanonicalWithin(path, "/System/Library") ||
           mosaicSandboxFastPathCanonicalWithin(path, "/usr/lib");
}

static inline int mosaicSandboxFastPathFilesystemWithin(const char* path,
                                                        const char* root,
                                                        int mayCreate) {
    if (path == NULL || root == NULL || path[0] != '/' || root[0] != '/') return 0;
    if (!mosaicSandboxFastPathWithin(path, root)) return 0;
    MosaicSandboxNativeRealpathFn realpathFn = mosaicSandboxFastPathNativeRealpath();
    if (realpathFn == NULL) return 0;
    char canonicalProbe[PATH_MAX];
    if (realpathFn(path, canonicalProbe) != NULL) {
        return mosaicSandboxFastPathCanonicalWithin(path, root);
    }
    if (!mayCreate) return 0;
    char parent[PATH_MAX];
    const size_t length = strnlen(path, sizeof(parent));
    if (length == 0 || length >= sizeof(parent)) return 0;
    memcpy(parent, path, length + 1);
    char* slash = strrchr(parent, '/');
    if (slash == NULL) return 0;
    if (slash == parent) slash[1] = '\0'; else *slash = '\0';
    return mosaicSandboxFastPathCanonicalWithin(parent, root);
}

static inline int mosaicSandboxFastPathFilesystemWithinRootList(const char* path,
                                                                const char* roots,
                                                                int mayCreate) {
    if (path == NULL || roots == NULL || roots[0] == '\0') return 0;
    const char* cursor = roots;
    while (*cursor != '\0') {
        const char* separator = strchr(cursor, ':');
        const size_t length = separator != NULL ? (size_t)(separator - cursor) : strlen(cursor);
        if (length > 0 && length < PATH_MAX) {
            char root[PATH_MAX];
            memcpy(root, cursor, length);
            root[length] = '\0';
            if (mosaicSandboxFastPathFilesystemWithin(path, root, mayCreate)) return 1;
        }
        if (separator == NULL) break;
        cursor = separator + 1;
    }
    return 0;
}

static inline int mosaicSandboxFastPathGuestExecutable(const char* path) {
    if (path == NULL || path[0] != '/') return 0;
    const char* bundleRoot = mosaicSandboxConfigValue("MOSAIC_GUEST_BUNDLE_PATH");
    if (mosaicSandboxFastPathCanonicalWithin(path, bundleRoot)) return 1;

    // Optional immutable runtime root for Mosaic-owned helper images. It is
    // deliberately separate from guest data/cache roots: writable guest data
    // must never become executable merely because it lives in the container.
    const char* runtimeRoot = mosaicSandboxConfigValue("MOSAIC_SANDBOX_RUNTIME_ROOT");
    if (mosaicSandboxFastPathCanonicalWithin(path, runtimeRoot)) return 1;

    // Compatible/audit profiles can receive additional immutable executable
    // roots discovered at launch (for example signed tool/provider closures).
    // The list is never honored in strict mode and every candidate is still
    // canonicalized before the decision.
    if (mosaicSandboxFastPathCompatibilityMode()) {
        return mosaicSandboxFastPathCanonicalWithinRootList(
            path, mosaicSandboxConfigValue("MOSAIC_SANDBOX_EXTRA_EXEC_ROOTS"));
    }
    return 0;
}

static inline int mosaicSandboxFastPathRunnerFramework(const char* path) {
    if (path == NULL || path[0] != '/') return 0;
    const char* frameworksRoot = mosaicSandboxConfigValue("MOSAIC_RUNNER_FRAMEWORKS_PATH");
    return mosaicSandboxFastPathCanonicalWithin(path, frameworksRoot);
}

static inline int mosaicSandboxFastPathWouldAllowDynamicLoad(const char* path) {
    if (path == NULL) return 1;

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

static inline int mosaicSandboxFastPathHexNibble(char value) {
    if (value >= '0' && value <= '9') return value - '0';
    if (value >= 'a' && value <= 'f') return value - 'a' + 10;
    if (value >= 'A' && value <= 'F') return value - 'A' + 10;
    return -1;
}

static inline int mosaicSandboxFastPathDecodeHex(const char* input, size_t length,
                                                 char* output, size_t capacity) {
    if (input == NULL || output == NULL || (length & 1u) != 0 || length / 2u + 1u > capacity) return 0;
    for (size_t index = 0; index < length; index += 2) {
        const int high = mosaicSandboxFastPathHexNibble(input[index]);
        const int low = mosaicSandboxFastPathHexNibble(input[index + 1]);
        if (high < 0 || low < 0) return 0;
        output[index / 2u] = (char)((high << 4) | low);
        if (output[index / 2u] == '\0') return 0;
    }
    output[length / 2u] = '\0';
    return output[0] == '/';
}

static inline int mosaicSandboxFastPathParseUnsigned(const char* input, size_t length,
                                                      unsigned long long* output) {
    if (input == NULL || output == NULL || length == 0 || length >= 32) return 0;
    char buffer[32];
    memcpy(buffer, input, length);
    buffer[length] = '\0';
    char* end = NULL;
    const unsigned long long value = strtoull(buffer, &end, 10);
    if (end == buffer || *end != '\0') return 0;
    *output = value;
    return 1;
}

static inline int mosaicSandboxFastPathCapabilityAllows(const char* path,
                                                         const char* operation,
                                                         int mayCreate) {
    const char* records = mosaicSandboxConfigValue("MOSAIC_SANDBOX_CAPABILITIES_V1");
    if (records == NULL || records[0] == '\0' || path == NULL || operation == NULL) return 0;
    const size_t operationLength = strlen(operation);
    const char* cursor = records;
    MosaicSandboxNativeLstatFn lstatFn = mosaicSandboxFastPathNativeLstat();
    MosaicSandboxNativeRealpathFn realpathFn = mosaicSandboxFastPathNativeRealpath();
    if (lstatFn == NULL || realpathFn == NULL) return 0;

    while (*cursor != '\0') {
        const char* endRecord = strchr(cursor, ';');
        if (endRecord == NULL) endRecord = cursor + strlen(cursor);
        const char* c1 = memchr(cursor, ',', (size_t)(endRecord - cursor));
        const char* c2 = c1 != NULL ? memchr(c1 + 1, ',', (size_t)(endRecord - (c1 + 1))) : NULL;
        const char* c3 = c2 != NULL ? memchr(c2 + 1, ',', (size_t)(endRecord - (c2 + 1))) : NULL;
        const char* c4 = c3 != NULL ? memchr(c3 + 1, ',', (size_t)(endRecord - (c3 + 1))) : NULL;
        if (c1 != NULL && c2 != NULL && c3 != NULL && c4 != NULL &&
            (size_t)(c1 - cursor) == operationLength &&
            memcmp(cursor, operation, operationLength) == 0 && c2 == c1 + 2 &&
            (c1[1] == 'e' || c1[1] == 't')) {
            unsigned long long expectedDevice = 0, expectedInode = 0;
            char root[PATH_MAX];
            if (mosaicSandboxFastPathParseUnsigned(c2 + 1, (size_t)(c3 - (c2 + 1)), &expectedDevice) &&
                mosaicSandboxFastPathParseUnsigned(c3 + 1, (size_t)(c4 - (c3 + 1)), &expectedInode) &&
                mosaicSandboxFastPathDecodeHex(c4 + 1, (size_t)(endRecord - (c4 + 1)), root, sizeof(root))) {
                struct stat anchor;
                if (lstatFn(root, &anchor) == 0 &&
                    (unsigned long long)anchor.st_dev == expectedDevice &&
                    (unsigned long long)anchor.st_ino == expectedInode) {
                    if (c1[1] == 't') {
                        if (mosaicSandboxFastPathFilesystemWithin(path, root, mayCreate)) return 1;
                    } else {
                        char canonicalPath[PATH_MAX], canonicalRoot[PATH_MAX];
                        if (realpathFn(path, canonicalPath) != NULL && realpathFn(root, canonicalRoot) != NULL &&
                            strcmp(canonicalPath, canonicalRoot) == 0) return 1;
                    }
                }
            }
        }
        if (*endRecord == '\0') break;
        cursor = endRecord + 1;
    }
    return 0;
}

static inline int mosaicSandboxFastPathResolvedWithin(const char* path,
                                                       const char* root,
                                                       int mayCreate) {
    if (path == NULL || root == NULL || path[0] != '/' || root[0] != '/') return 0;
    MosaicSandboxNativeRealpathFn realpathFn = mosaicSandboxFastPathNativeRealpath();
    if (realpathFn == NULL) return 0;
    char canonicalRoot[PATH_MAX];
    if (realpathFn(root, canonicalRoot) == NULL) return 0;
    char canonicalPath[PATH_MAX];
    if (realpathFn(path, canonicalPath) != NULL)
        return mosaicSandboxFastPathWithin(canonicalPath, canonicalRoot);
    if (!mayCreate) return 0;
    char parent[PATH_MAX];
    const size_t length = strnlen(path, sizeof(parent));
    if (length == 0 || length >= sizeof(parent)) return 0;
    memcpy(parent, path, length + 1);
    char* slash = strrchr(parent, '/');
    if (slash == NULL) return 0;
    if (slash == parent) slash[1] = '\0'; else *slash = '\0';
    if (realpathFn(parent, canonicalPath) == NULL) return 0;
    return mosaicSandboxFastPathWithin(canonicalPath, canonicalRoot);
}

static inline int mosaicSandboxFastPathResolvedExactly(const char* path, const char* root) {
    if (path == NULL || root == NULL || path[0] != '/' || root[0] != '/') return 0;
    MosaicSandboxNativeRealpathFn realpathFn = mosaicSandboxFastPathNativeRealpath();
    if (realpathFn == NULL) return 0;
    char canonicalPath[PATH_MAX], canonicalRoot[PATH_MAX];
    return realpathFn(path, canonicalPath) != NULL && realpathFn(root, canonicalRoot) != NULL &&
           strcmp(canonicalPath, canonicalRoot) == 0;
}

static inline int mosaicSandboxFastPathAnchorMutation(const char* path, const char* operation) {
    if (path == NULL || operation == NULL) return 0;
    const int mutatesAnchor = strcmp(operation, "write") == 0 ||
        strcmp(operation, "chmod") == 0 || strcmp(operation, "remove") == 0 ||
        strcmp(operation, "rename") == 0 || strcmp(operation, "symlink") == 0 ||
        strcmp(operation, "link") == 0;
    if (!mutatesAnchor) return 0;
    const char* roots[] = {
        mosaicSandboxConfigValue("MOSAIC_SANDBOX_DATA_ROOT"),
        mosaicSandboxConfigValue("MOSAIC_SANDBOX_CACHE_ROOT"),
        mosaicSandboxConfigValue("MOSAIC_SANDBOX_TEMP_ROOT"),
        mosaicSandboxConfigValue("MOSAIC_SANDBOX_OWN_APPDATA_ROOT"),
    };
    for (size_t index = 0; index < sizeof(roots) / sizeof(roots[0]); ++index) {
        const char* root = roots[index];
        if (root != NULL && root[0] == '/' &&
            (mosaicSandboxFastPathResolvedExactly(path, root) ||
             (mosaicSandboxFastPathWithin(path, root) && mosaicSandboxFastPathWithin(root, path))))
            return 1;
    }
    return 0;
}

static inline int mosaicSandboxFastPathForeignAppData(const char* path, int mayCreate) {
    const char* appDataRoot = mosaicSandboxConfigValue("MOSAIC_SANDBOX_APPDATA_ROOT");
    if (appDataRoot == NULL || appDataRoot[0] != '/' ||
        !mosaicSandboxFastPathResolvedWithin(path, appDataRoot, mayCreate)) return 0;
    const char* ownRoot = mosaicSandboxConfigValue("MOSAIC_SANDBOX_OWN_APPDATA_ROOT");
    if (ownRoot != NULL && ownRoot[0] == '/' &&
        mosaicSandboxFastPathResolvedWithin(path, ownRoot, mayCreate)) return 0;
    return 1;
}

static inline int mosaicSandboxFastPathPrivateRootAllows(const char* path,
                                                         const char* root,
                                                         const char* operation,
                                                         int mayCreate) {
    if (path == NULL || root == NULL || operation == NULL) return 0;
    const int exactRoot = mosaicSandboxFastPathWithin(path, root) &&
                          mosaicSandboxFastPathWithin(root, path);
    if (exactRoot && (strcmp(operation, "write") == 0 ||
                      strcmp(operation, "chmod") == 0 ||
                      strcmp(operation, "remove") == 0 ||
                      strcmp(operation, "rename") == 0 ||
                      strcmp(operation, "symlink") == 0 ||
                      strcmp(operation, "link") == 0)) return 0;
    return mosaicSandboxFastPathFilesystemWithin(path, root, mayCreate);
}

static inline int mosaicSandboxFastPathFilesystemOperationWrites(const char* operation) {
    if (operation == NULL) return 0;
    return strcmp(operation, "write") == 0 || strcmp(operation, "create") == 0 ||
           strcmp(operation, "mkdir") == 0 || strcmp(operation, "remove") == 0 ||
           strcmp(operation, "rename") == 0 || strcmp(operation, "symlink") == 0 ||
           strcmp(operation, "link") == 0 || strcmp(operation, "chmod") == 0;
}

static inline int mosaicSandboxFastPathWouldAllowFilesystem(const char* path,
                                                            const char* operation) {
    if (path == NULL || path[0] != '/' || operation == NULL) return 0;
    const int writes = mosaicSandboxFastPathFilesystemOperationWrites(operation);
    const int mayCreate = strcmp(operation, "create") == 0 || strcmp(operation, "mkdir") == 0 ||
                          strcmp(operation, "symlink") == 0 || strcmp(operation, "link") == 0 ||
                          strcmp(operation, "rename") == 0;
    const int compatible = mosaicSandboxFastPathCompatibilityMode();
    const char* vfsRoot = mosaicSandboxConfigValue("MOSAIC_GUEST_ROOT");
    if (vfsRoot == NULL || vfsRoot[0] != '/') vfsRoot = mosaicSandboxConfigValue("MOSAIC_CLI_ROOT");

    // AppData tenancy is a hard Mosaic boundary in both Compatible and Strict.
    // Check the resolved target too, so a symlink from /Files or /Shared cannot
    // become an alias into another application's AppData. Persisted grants never
    // override this boundary.
    if (mosaicSandboxFastPathForeignAppData(path, mayCreate)) return 0;
    // The app-private directory identities are capability anchors. Their contents
    // are writable, but the roots themselves cannot be retargeted.
    if (mosaicSandboxFastPathAnchorMutation(path, operation)) return 0;

    // Strict mode gets only app-private writable capabilities by default. The
    // complete shared VFS is intentionally ambient only in compatible/audit.
    if (mosaicSandboxFastPathPrivateRootAllows(path, mosaicSandboxConfigValue("MOSAIC_SANDBOX_DATA_ROOT"), operation, mayCreate) ||
        mosaicSandboxFastPathPrivateRootAllows(path, mosaicSandboxConfigValue("MOSAIC_SANDBOX_CACHE_ROOT"), operation, mayCreate) ||
        mosaicSandboxFastPathPrivateRootAllows(path, mosaicSandboxConfigValue("MOSAIC_SANDBOX_TEMP_ROOT"), operation, mayCreate)) return 1;
    if (mosaicSandboxFastPathCapabilityAllows(path, operation, mayCreate)) return 1;
    if (mosaicSandboxFastPathFilesystemWithinRootList(path,
            mosaicSandboxConfigValue("MOSAIC_SANDBOX_USER_WRITE_ROOTS"), mayCreate)) return 1;
    if (compatible && mosaicSandboxFastPathFilesystemWithin(path, vfsRoot, mayCreate)) return 1;
    if (writes) return compatible && mosaicSandboxFastPathFilesystemWithinRootList(path,
        mosaicSandboxConfigValue("MOSAIC_SANDBOX_EXTRA_WRITE_ROOTS"), mayCreate);

    if (mosaicSandboxFastPathFilesystemWithin(path, mosaicSandboxConfigValue("MOSAIC_GUEST_BUNDLE_PATH"), 0) ||
        mosaicSandboxFastPathFilesystemWithin(path, mosaicSandboxConfigValue("MOSAIC_RUNNER_FRAMEWORKS_PATH"), 0) ||
        mosaicSandboxFastPathFilesystemWithin(path, mosaicSandboxConfigValue("MOSAIC_SANDBOX_RUNTIME_ROOT"), 0)) return 1;
    if (mosaicSandboxFastPathFilesystemWithinRootList(path,
            mosaicSandboxConfigValue("MOSAIC_SANDBOX_USER_READ_ROOTS"), 0)) return 1;
    if (!mosaicSandboxFastPathCompatibilityMode()) return 0;
    return mosaicSandboxFastPathSystemReadable(path) ||
           mosaicSandboxFastPathFilesystemWithin(path, "/Library/Frameworks", 0) ||
           mosaicSandboxFastPathFilesystemWithin(path, "/usr/share", 0) ||
           mosaicSandboxFastPathFilesystemWithinRootList(path,
               mosaicSandboxConfigValue("MOSAIC_SANDBOX_EXTRA_READ_ROOTS"), 0);
}

static inline int mosaicSandboxFastPathAllowsDynamicLoad(const char* path) {
    if (mosaicSandboxFastPathDisabled() || mosaicSandboxFastPathAuditOnly()) return 1;
    return mosaicSandboxFastPathWouldAllowDynamicLoad(path);
}

static inline int mosaicSandboxFastPathWouldAllowExec(const char* path) {
    return mosaicSandboxFastPathGuestExecutable(path);
}

static inline int mosaicSandboxFastPathAllowsExec(const char* path) {
    if (mosaicSandboxFastPathDisabled() || mosaicSandboxFastPathAuditOnly()) return 1;
    return mosaicSandboxFastPathWouldAllowExec(path);
}

#endif  // MOSAIC_SANDBOX_FAST_PATH_H
