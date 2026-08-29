/*
 * Mosaic — guest userland path compatibility facade.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Maps desktop-style guest absolute paths such as /home/admin and /tmp
 *         into MOSAIC_CLI_ROOT while preserving required native iOS system
 *         namespaces. Relative paths remain native relative to the already
 *         sandboxed process cwd.
 * Changelog: 2026-08-29 — initial userland path virtualization.
 */

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

static int mosaicPathIsNativeSystem(const char* path) {
    if (path == NULL || path[0] != '/') return 0;
    static const char* prefixes[] = {
        "/System", "/usr/lib", "/dev", "/etc", "/private/etc", "/var/run",
    };
    for (size_t index = 0; index < sizeof(prefixes) / sizeof(prefixes[0]); ++index) {
        const size_t length = strlen(prefixes[index]);
        if (strncmp(path, prefixes[index], length) == 0 &&
            (path[length] == '\0' || path[length] == '/')) return 1;
    }
    return 0;
}

static int mosaicNormalizeGuestAbsolute(const char* path,
                                        char* output,
                                        size_t outputCapacity) {
    if (path == NULL || path[0] != '/' || output == NULL || outputCapacity < 2) return 0;
    size_t out = 0;
    output[out++] = '/';
    const char* cursor = path;
    while (*cursor == '/') ++cursor;
    while (*cursor != '\0') {
        const char* component = cursor;
        while (*cursor != '\0' && *cursor != '/') ++cursor;
        const size_t length = (size_t)(cursor - component);
        while (*cursor == '/') ++cursor;
        if (length == 0 || (length == 1 && component[0] == '.')) continue;
        if (length == 2 && component[0] == '.' && component[1] == '.') {
            if (out <= 1) continue;
            if (output[out - 1] == '/') --out;
            while (out > 1 && output[out - 1] != '/') --out;
            continue;
        }
        if (out > 1 && output[out - 1] != '/') {
            if (out + 1 >= outputCapacity) return 0;
            output[out++] = '/';
        }
        if (out + length >= outputCapacity) return 0;
        memcpy(output + out, component, length);
        out += length;
    }
    if (out > 1 && output[out - 1] == '/') --out;
    output[out] = '\0';
    return 1;
}

static const char* mosaicTranslatePath(const char* path,
                                       char* storage,
                                       size_t storageCapacity) {
    if (path == NULL || path[0] != '/' || mosaicPathIsNativeSystem(path)) return path;
    const char* root = getenv("MOSAIC_CLI_ROOT");
    if (root == NULL || root[0] != '/') return path;

    /* Already-native paths inside the configured root must never be prefixed a
     * second time. This is common when a runtime resolves cwd before open(). */
    const size_t rootLength = strlen(root);
    if (strncmp(path, root, rootLength) == 0 &&
        (path[rootLength] == '\0' || path[rootLength] == '/')) return path;

    char normalized[PATH_MAX];
    if (!mosaicNormalizeGuestAbsolute(path, normalized, sizeof(normalized))) {
        errno = ENAMETOOLONG;
        return NULL;
    }
    const size_t normalizedLength = strlen(normalized);
    if (rootLength + normalizedLength + 1 > storageCapacity) {
        errno = ENAMETOOLONG;
        return NULL;
    }
    memcpy(storage, root, rootLength);
    memcpy(storage + rootLength, normalized, normalizedLength + 1);
    return storage;
}

#define MOSAIC_NATIVE_FN(type, name) \
    static type mosaic_native_##name(void) { \
        static type fn; \
        if (fn == NULL) fn = (type)dlsym(RTLD_NEXT, #name); \
        return fn; \
    }

typedef int (*MosaicOpenFn)(const char*, int, ...);
typedef int (*MosaicAccessFn)(const char*, int);
typedef int (*MosaicChdirFn)(const char*);
typedef int (*MosaicStatFn)(const char*, struct stat*);
typedef int (*MosaicLstatFn)(const char*, struct stat*);
typedef int (*MosaicUnlinkFn)(const char*);
typedef int (*MosaicMkdirFn)(const char*, mode_t);
typedef int (*MosaicRmdirFn)(const char*);
typedef int (*MosaicChmodFn)(const char*, mode_t);
typedef int (*MosaicRenameFn)(const char*, const char*);
typedef int (*MosaicSymlinkFn)(const char*, const char*);
typedef int (*MosaicLinkFn)(const char*, const char*);
typedef char* (*MosaicRealpathFn)(const char*, char*);

MOSAIC_NATIVE_FN(MosaicOpenFn, open)
MOSAIC_NATIVE_FN(MosaicAccessFn, access)
MOSAIC_NATIVE_FN(MosaicChdirFn, chdir)
MOSAIC_NATIVE_FN(MosaicStatFn, stat)
MOSAIC_NATIVE_FN(MosaicLstatFn, lstat)
MOSAIC_NATIVE_FN(MosaicUnlinkFn, unlink)
MOSAIC_NATIVE_FN(MosaicMkdirFn, mkdir)
MOSAIC_NATIVE_FN(MosaicRmdirFn, rmdir)
MOSAIC_NATIVE_FN(MosaicChmodFn, chmod)
MOSAIC_NATIVE_FN(MosaicRenameFn, rename)
MOSAIC_NATIVE_FN(MosaicSymlinkFn, symlink)
MOSAIC_NATIVE_FN(MosaicLinkFn, link)
MOSAIC_NATIVE_FN(MosaicRealpathFn, realpath)

__attribute__((used, visibility("default")))
int open(const char* path, int flags, ...) {
    MosaicOpenFn native = mosaic_native_open();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char translated[PATH_MAX];
    const char* actual = mosaicTranslatePath(path, translated, sizeof(translated));
    if (actual == NULL) return -1;
    mode_t mode = 0;
    if ((flags & O_CREAT) != 0) {
        va_list args;
        va_start(args, flags);
        mode = (mode_t)va_arg(args, int);
        va_end(args);
        return native(actual, flags, mode);
    }
    return native(actual, flags);
}

#define MOSAIC_ONE_PATH_WRAPPER(name, type, args, callargs) \
    __attribute__((used, visibility("default"))) \
    int name args { \
        type native = mosaic_native_##name(); \
        if (native == NULL) { errno = ENOSYS; return -1; } \
        char translated[PATH_MAX]; \
        const char* actual = mosaicTranslatePath(path, translated, sizeof(translated)); \
        if (actual == NULL) return -1; \
        return native callargs; \
    }

MOSAIC_ONE_PATH_WRAPPER(access, MosaicAccessFn, (const char* path, int mode), (actual, mode))
MOSAIC_ONE_PATH_WRAPPER(chdir, MosaicChdirFn, (const char* path), (actual))
MOSAIC_ONE_PATH_WRAPPER(stat, MosaicStatFn, (const char* path, struct stat* status), (actual, status))
MOSAIC_ONE_PATH_WRAPPER(lstat, MosaicLstatFn, (const char* path, struct stat* status), (actual, status))
MOSAIC_ONE_PATH_WRAPPER(unlink, MosaicUnlinkFn, (const char* path), (actual))
MOSAIC_ONE_PATH_WRAPPER(mkdir, MosaicMkdirFn, (const char* path, mode_t mode), (actual, mode))
MOSAIC_ONE_PATH_WRAPPER(rmdir, MosaicRmdirFn, (const char* path), (actual))
MOSAIC_ONE_PATH_WRAPPER(chmod, MosaicChmodFn, (const char* path, mode_t mode), (actual, mode))

__attribute__((used, visibility("default")))
int rename(const char* from, const char* to) {
    MosaicRenameFn native = mosaic_native_rename();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char fromStorage[PATH_MAX], toStorage[PATH_MAX];
    const char* actualFrom = mosaicTranslatePath(from, fromStorage, sizeof(fromStorage));
    const char* actualTo = mosaicTranslatePath(to, toStorage, sizeof(toStorage));
    if (actualFrom == NULL || actualTo == NULL) return -1;
    return native(actualFrom, actualTo);
}

__attribute__((used, visibility("default")))
int symlink(const char* target, const char* linkPath) {
    MosaicSymlinkFn native = mosaic_native_symlink();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char linkStorage[PATH_MAX];
    const char* actualLink = mosaicTranslatePath(linkPath, linkStorage, sizeof(linkStorage));
    if (actualLink == NULL) return -1;
    /* Preserve guest target text. Absolute symlink targets are translated only
     * when a later path operation dereferences them through this facade. */
    return native(target, actualLink);
}

__attribute__((used, visibility("default")))
int link(const char* target, const char* linkPath) {
    MosaicLinkFn native = mosaic_native_link();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char targetStorage[PATH_MAX], linkStorage[PATH_MAX];
    const char* actualTarget = mosaicTranslatePath(target, targetStorage, sizeof(targetStorage));
    const char* actualLink = mosaicTranslatePath(linkPath, linkStorage, sizeof(linkStorage));
    if (actualTarget == NULL || actualLink == NULL) return -1;
    return native(actualTarget, actualLink);
}

__attribute__((used, visibility("default")))
char* realpath(const char* path, char* resolved) {
    MosaicRealpathFn native = mosaic_native_realpath();
    if (native == NULL) { errno = ENOSYS; return NULL; }
    char storage[PATH_MAX];
    const char* actual = mosaicTranslatePath(path, storage, sizeof(storage));
    if (actual == NULL) return NULL;
    char nativeResult[PATH_MAX];
    char* value = native(actual, nativeResult);
    if (value == NULL) return NULL;
    const char* root = getenv("MOSAIC_CLI_ROOT");
    const char* guest = nativeResult;
    if (root != NULL) {
        const size_t rootLength = strlen(root);
        if (strncmp(nativeResult, root, rootLength) == 0 &&
            (nativeResult[rootLength] == '\0' || nativeResult[rootLength] == '/')) {
            guest = nativeResult + rootLength;
            if (*guest == '\0') guest = "/";
        }
    }
    if (resolved == NULL) return strdup(guest);
    const size_t length = strlen(guest) + 1;
    if (length > PATH_MAX) { errno = ENAMETOOLONG; return NULL; }
    memcpy(resolved, guest, length);
    return resolved;
}
