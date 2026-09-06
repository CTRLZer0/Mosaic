/*
 * Mosaic — guest userland path compatibility facade.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Maps desktop-style guest absolute paths such as /home/admin and /tmp
 *         into MOSAIC_CLI_ROOT while preserving required native iOS system
 *         namespaces. Paths returned to guests are translated back.
 * Changelog:
 * - 2026-08-29: round-trip getcwd/realpath/readlink and translate symlink targets.
 * - 2026-08-29: initial userland path virtualization.
 */

#include <dirent.h>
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

static int mosaicPathWithinEnvironmentRoot(const char* path, const char* key) {
    if (path == NULL || path[0] != '/' || key == NULL) return 0;
    const char* root = getenv(key);
    if (root == NULL || root[0] != '/') return 0;
    const size_t length = strlen(root);
    return strncmp(path, root, length) == 0 &&
           (path[length] == '\0' || path[length] == '/');
}

static int mosaicPathIsNativeRuntime(const char* path) {
    // These roots are native implementation details of the runner. Translating
    // them through the guest VFS would make the sandbox inspect a different
    // object than dyld is about to load and would incorrectly reject signed
    // guest images/providers as being outside their executable boundary.
    return mosaicPathWithinEnvironmentRoot(path, "MOSAIC_GUEST_BUNDLE_PATH") ||
           mosaicPathWithinEnvironmentRoot(path, "MOSAIC_RUNNER_FRAMEWORKS_PATH") ||
           mosaicPathWithinEnvironmentRoot(path, "MOSAIC_SANDBOX_RUNTIME_ROOT");
}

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
    if (path == NULL || path[0] != '/' || mosaicPathIsNativeSystem(path) ||
        mosaicPathIsNativeRuntime(path)) return path;
    const char* root = getenv("MOSAIC_CLI_ROOT");
    if (root == NULL || root[0] != '/') return path;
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

static const char* mosaicGuestPathFromNative(const char* nativePath) {
    if (nativePath == NULL) return NULL;
    const char* root = getenv("MOSAIC_CLI_ROOT");
    if (root == NULL || root[0] != '/') return nativePath;
    const size_t rootLength = strlen(root);
    if (strncmp(nativePath, root, rootLength) != 0 ||
        (nativePath[rootLength] != '\0' && nativePath[rootLength] != '/')) return nativePath;
    const char* guest = nativePath + rootLength;
    return *guest == '\0' ? "/" : guest;
}

#define MOSAIC_NATIVE_FN(type, name) \
    static type mosaic_native_##name(void) { \
        static type fn; \
        if (fn == NULL) fn = (type)dlsym(RTLD_NEXT, #name); \
        return fn; \
    }

typedef int (*MosaicOpenFn)(const char*, int, ...);
typedef int (*MosaicOpenAtFn)(int, const char*, int, ...);
typedef FILE* (*MosaicFopenFn)(const char*, const char*);
typedef DIR* (*MosaicOpendirFn)(const char*);
typedef int (*MosaicAccessFn)(const char*, int);
typedef int (*MosaicChdirFn)(const char*);
typedef char* (*MosaicGetcwdFn)(char*, size_t);
typedef int (*MosaicStatFn)(const char*, struct stat*);
typedef int (*MosaicLstatFn)(const char*, struct stat*);
typedef int (*MosaicUnlinkFn)(const char*);
typedef int (*MosaicMkdirFn)(const char*, mode_t);
typedef int (*MosaicRmdirFn)(const char*);
typedef int (*MosaicChmodFn)(const char*, mode_t);
typedef int (*MosaicRenameFn)(const char*, const char*);
typedef int (*MosaicSymlinkFn)(const char*, const char*);
typedef int (*MosaicLinkFn)(const char*, const char*);
typedef ssize_t (*MosaicReadlinkFn)(const char*, char*, size_t);
typedef char* (*MosaicRealpathFn)(const char*, char*);

MOSAIC_NATIVE_FN(MosaicOpenFn, open)
MOSAIC_NATIVE_FN(MosaicOpenAtFn, openat)
MOSAIC_NATIVE_FN(MosaicFopenFn, fopen)
MOSAIC_NATIVE_FN(MosaicOpendirFn, opendir)
MOSAIC_NATIVE_FN(MosaicAccessFn, access)
MOSAIC_NATIVE_FN(MosaicChdirFn, chdir)
MOSAIC_NATIVE_FN(MosaicGetcwdFn, getcwd)
MOSAIC_NATIVE_FN(MosaicStatFn, stat)
MOSAIC_NATIVE_FN(MosaicLstatFn, lstat)
MOSAIC_NATIVE_FN(MosaicUnlinkFn, unlink)
MOSAIC_NATIVE_FN(MosaicMkdirFn, mkdir)
MOSAIC_NATIVE_FN(MosaicRmdirFn, rmdir)
MOSAIC_NATIVE_FN(MosaicChmodFn, chmod)
MOSAIC_NATIVE_FN(MosaicRenameFn, rename)
MOSAIC_NATIVE_FN(MosaicSymlinkFn, symlink)
MOSAIC_NATIVE_FN(MosaicLinkFn, link)
MOSAIC_NATIVE_FN(MosaicReadlinkFn, readlink)
MOSAIC_NATIVE_FN(MosaicRealpathFn, realpath)

__attribute__((used, visibility("default")))
int open(const char* path, int flags, ...) {
    MosaicOpenFn native = mosaic_native_open();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char translated[PATH_MAX];
    const char* actual = mosaicTranslatePath(path, translated, sizeof(translated));
    if (actual == NULL) return -1;
    if ((flags & O_CREAT) != 0) {
        va_list args;
        va_start(args, flags);
        const mode_t mode = (mode_t)va_arg(args, int);
        va_end(args);
        return native(actual, flags, mode);
    }
    return native(actual, flags);
}

__attribute__((used, visibility("default")))
int openat(int directoryFD, const char* path, int flags, ...) {
    MosaicOpenAtFn native = mosaic_native_openat();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char translated[PATH_MAX];
    const char* actual = path != NULL && path[0] == '/'
        ? mosaicTranslatePath(path, translated, sizeof(translated)) : path;
    if (actual == NULL) return -1;
    if ((flags & O_CREAT) != 0) {
        va_list args;
        va_start(args, flags);
        const mode_t mode = (mode_t)va_arg(args, int);
        va_end(args);
        return native(directoryFD, actual, flags, mode);
    }
    return native(directoryFD, actual, flags);
}

__attribute__((used, visibility("default")))
FILE* fopen(const char* path, const char* mode) {
    MosaicFopenFn native = mosaic_native_fopen();
    if (native == NULL) { errno = ENOSYS; return NULL; }
    char translated[PATH_MAX];
    const char* actual = mosaicTranslatePath(path, translated, sizeof(translated));
    return actual == NULL ? NULL : native(actual, mode);
}

__attribute__((used, visibility("default")))
DIR* opendir(const char* path) {
    MosaicOpendirFn native = mosaic_native_opendir();
    if (native == NULL) { errno = ENOSYS; return NULL; }
    char translated[PATH_MAX];
    const char* actual = mosaicTranslatePath(path, translated, sizeof(translated));
    return actual == NULL ? NULL : native(actual);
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
char* getcwd(char* buffer, size_t size) {
    MosaicGetcwdFn native = mosaic_native_getcwd();
    if (native == NULL) { errno = ENOSYS; return NULL; }
    char nativePath[PATH_MAX];
    if (native(nativePath, sizeof(nativePath)) == NULL) return NULL;
    const char* guest = mosaicGuestPathFromNative(nativePath);
    const size_t required = strlen(guest) + 1;
    if (buffer == NULL) {
        char* allocated = malloc(required);
        if (allocated == NULL) return NULL;
        memcpy(allocated, guest, required);
        return allocated;
    }
    if (size < required) { errno = ERANGE; return NULL; }
    memcpy(buffer, guest, required);
    return buffer;
}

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
    char targetStorage[PATH_MAX], linkStorage[PATH_MAX];
    const char* actualTarget = target != NULL && target[0] == '/'
        ? mosaicTranslatePath(target, targetStorage, sizeof(targetStorage)) : target;
    const char* actualLink = mosaicTranslatePath(linkPath, linkStorage, sizeof(linkStorage));
    if (actualTarget == NULL || actualLink == NULL) return -1;
    return native(actualTarget, actualLink);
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
ssize_t readlink(const char* path, char* buffer, size_t capacity) {
    MosaicReadlinkFn native = mosaic_native_readlink();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char pathStorage[PATH_MAX], nativeTarget[PATH_MAX];
    const char* actual = mosaicTranslatePath(path, pathStorage, sizeof(pathStorage));
    if (actual == NULL) return -1;
    const ssize_t count = native(actual, nativeTarget, sizeof(nativeTarget) - 1);
    if (count < 0) return count;
    nativeTarget[count] = '\0';
    const char* guest = nativeTarget[0] == '/' ? mosaicGuestPathFromNative(nativeTarget) : nativeTarget;
    const size_t length = strlen(guest);
    if (length > capacity) {
        if (capacity != 0) memcpy(buffer, guest, capacity);
        return (ssize_t)capacity;
    }
    if (length != 0) memcpy(buffer, guest, length);
    return (ssize_t)length;
}

__attribute__((used, visibility("default")))
char* realpath(const char* path, char* resolved) {
    MosaicRealpathFn native = mosaic_native_realpath();
    if (native == NULL) { errno = ENOSYS; return NULL; }
    char storage[PATH_MAX];
    const char* actual = mosaicTranslatePath(path, storage, sizeof(storage));
    if (actual == NULL) return NULL;
    char nativeResult[PATH_MAX];
    if (native(actual, nativeResult) == NULL) return NULL;
    const char* guest = mosaicGuestPathFromNative(nativeResult);
    if (resolved == NULL) return strdup(guest);
    const size_t length = strlen(guest) + 1;
    if (length > PATH_MAX) { errno = ENAMETOOLONG; return NULL; }
    memcpy(resolved, guest, length);
    return resolved;
}
