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
 * - 2026-09-07: unify GUI/CLI path translation under MOSAIC_GUEST_ROOT and expand *at coverage.
 * - 2026-09-07: allow the standard guest VFS to own /etc and /var/run.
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
#include <sys/mount.h>
#include <sys/time.h>
#include <unistd.h>

#include "MosaicSandboxFastPath.h"
#include "MosaicSandboxPermissionGate.h"

#ifdef MOSAIC_PATH_COMPAT_TESTING
extern void mosaicPathCompatTestAfterAuthorization(const char* path);
#define MOSAIC_PATH_COMPAT_AFTER_AUTHORIZATION(path) \
    mosaicPathCompatTestAfterAuthorization(path)
#else
#define MOSAIC_PATH_COMPAT_AFTER_AUTHORIZATION(path) ((void)(path))
#endif

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

static int mosaicPathWithinEnvironmentRoot(const char* path, const char* key) {
    if (path == NULL || path[0] != '/' || key == NULL) return 0;
    const char* root = mosaicSandboxConfigValue(key);
    return root != NULL && root[0] == '/' && mosaicSandboxFastPathWithin(path, root);
}

static int mosaicPathWithinEnvironmentRootList(const char* path, const char* key) {
    if (path == NULL || path[0] != '/' || key == NULL) return 0;
    const char* roots = mosaicSandboxConfigValue(key);
    if (roots == NULL || roots[0] == '\0') return 0;
    const char* cursor = roots;
    while (*cursor != '\0') {
        const char* separator = strchr(cursor, ':');
        const size_t length = separator != NULL
            ? (size_t)(separator - cursor) : strlen(cursor);
        if (length > 0 && length < PATH_MAX) {
            char root[PATH_MAX];
            memcpy(root, cursor, length);
            root[length] = '\0';
            if (root[0] == '/' && mosaicSandboxFastPathWithin(path, root)) return 1;
        }
        if (separator == NULL) break;
        cursor = separator + 1;
    }
    return 0;
}

static int mosaicPathIsNativeRuntime(const char* path) {
    // These roots are native implementation details of the runner. Translating
    // them through the guest VFS would make the sandbox inspect a different
    // object than dyld is about to load and would incorrectly reject signed
    // guest images/providers as being outside their executable boundary.
    if (mosaicPathWithinEnvironmentRoot(path, "MOSAIC_GUEST_BUNDLE_PATH") ||
        mosaicPathWithinEnvironmentRoot(path, "MOSAIC_RUNNER_FRAMEWORKS_PATH") ||
        mosaicPathWithinEnvironmentRoot(path, "MOSAIC_RUNNER_APP_GROUP_PATH") ||
        mosaicPathWithinEnvironmentRoot(path, "MOSAIC_SANDBOX_RUNTIME_ROOT")) {
        return 1;
    }
    if (!mosaicSandboxFastPathCompatibilityMode()) return 0;
    return mosaicPathWithinEnvironmentRootList(path, "MOSAIC_SANDBOX_EXTRA_EXEC_ROOTS") ||
           mosaicPathWithinEnvironmentRootList(path, "MOSAIC_SANDBOX_EXTRA_READ_ROOTS");
}

static int mosaicEnvironmentFlagEnabled(const char* key) {
    const char* value = key != NULL ? mosaicSandboxConfigValue(key) : NULL;
    return value != NULL && value[0] != '\0' && strcmp(value, "0") != 0 &&
           strcmp(value, "false") != 0 && strcmp(value, "no") != 0;
}

static int mosaicPathHasPrefix(const char* path, const char* prefix) {
    const size_t length = strlen(prefix);
    return strncmp(path, prefix, length) == 0 &&
           (path[length] == '\0' || path[length] == '/');
}

static int mosaicPathIsNativeSystem(const char* path) {
    if (path == NULL || path[0] != '/') return 0;
    static const char* alwaysNative[] = {
        "/System", "/usr/lib", "/dev", "/private/etc",
    };
    for (size_t index = 0; index < sizeof(alwaysNative) / sizeof(alwaysNative[0]); ++index) {
        if (mosaicPathHasPrefix(path, alwaysNative[index])) return 1;
    }

    // Legacy runners exposed these paths directly from iOS. A standard Mosaic
    // guest namespace owns them instead, with Darwin-compatible aliases under
    // /private. Keep the old behavior unless the launcher explicitly opts in.
    if (!mosaicEnvironmentFlagEnabled("MOSAIC_GUEST_STANDARD_VFS")) {
        return mosaicPathHasPrefix(path, "/etc") || mosaicPathHasPrefix(path, "/var/run");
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

static const char* mosaicGuestRoot(void) {
    const char* root = mosaicSandboxConfigValue("MOSAIC_GUEST_ROOT");
    if (root == NULL || root[0] != '/') root = mosaicSandboxConfigValue("MOSAIC_CLI_ROOT");
    return root;
}

static int mosaicTranslatePrivateAlias(const char* path,
                                       const char* guestKey,
                                       const char* nativeKey,
                                       char* storage,
                                       size_t storageCapacity,
                                       const char** translatedOut) {
    if (path == NULL || guestKey == NULL || nativeKey == NULL || translatedOut == NULL) return 0;
    const char* guest = mosaicSandboxConfigValue(guestKey);
    const char* native = mosaicSandboxConfigValue(nativeKey);
    if (guest == NULL || native == NULL || guest[0] != '/' || native[0] != '/') return 0;
    if (mosaicSandboxFastPathWithin(path, native)) {
        *translatedOut = path;
        return 1;
    }
    char normalized[PATH_MAX];
    if (!mosaicNormalizeGuestAbsolute(path, normalized, sizeof(normalized))) {
        errno = ENAMETOOLONG;
        *translatedOut = NULL;
        return 1;
    }
    if (!mosaicSandboxFastPathWithin(normalized, guest)) return 0;
    const size_t guestLength = strlen(guest);
    const char* suffix = normalized + guestLength;
    const size_t nativeLength = strlen(native);
    const size_t suffixLength = strlen(suffix);
    if (nativeLength + suffixLength + 1 > storageCapacity) {
        errno = ENAMETOOLONG;
        *translatedOut = NULL;
        return 1;
    }
    memcpy(storage, native, nativeLength);
    memcpy(storage + nativeLength, suffix, suffixLength + 1);
    *translatedOut = storage;
    return 1;
}

static const char* mosaicGuestAliasFromNative(const char* nativePath,
                                               const char* guestKey,
                                               const char* nativeKey,
                                               char* storage,
                                               size_t storageCapacity) {
    const char* guest = mosaicSandboxConfigValue(guestKey);
    const char* native = mosaicSandboxConfigValue(nativeKey);
    if (nativePath == NULL || guest == NULL || native == NULL ||
        guest[0] != '/' || native[0] != '/' || !mosaicSandboxFastPathWithin(nativePath, native)) return NULL;
    const size_t nativeLength = strlen(native);
    const char* suffix = nativePath + nativeLength;
    const size_t guestLength = strlen(guest);
    const size_t suffixLength = strlen(suffix);
    if (guestLength + suffixLength + 1 > storageCapacity) return NULL;
    memcpy(storage, guest, guestLength);
    memcpy(storage + guestLength, suffix, suffixLength + 1);
    return storage;
}

static const char* mosaicTranslatePath(const char* path,
                                       char* storage,
                                       size_t storageCapacity) {
    if (path == NULL || path[0] != '/') return path;
    const char* privatePath = NULL;
    if (mosaicSandboxFastPathWithin(path, "/private/tmp")) {
        const char* nativeTmp = mosaicSandboxConfigValue("MOSAIC_SANDBOX_TEMP_ROOT");
        if (nativeTmp != NULL && nativeTmp[0] == '/') {
            const char* suffix = path + strlen("/private/tmp");
            const size_t nativeLength = strlen(nativeTmp);
            const size_t suffixLength = strlen(suffix);
            if (nativeLength + suffixLength + 1 > storageCapacity) {
                errno = ENAMETOOLONG;
                return NULL;
            }
            memcpy(storage, nativeTmp, nativeLength);
            memcpy(storage + nativeLength, suffix, suffixLength + 1);
            return storage;
        }
    }
    if (mosaicTranslatePrivateAlias(path, "MOSAIC_GUEST_CACHE", "MOSAIC_GUEST_CACHE_NATIVE",
                                    storage, storageCapacity, &privatePath) ||
        mosaicTranslatePrivateAlias(path, "MOSAIC_GUEST_HOME", "MOSAIC_GUEST_HOME_NATIVE",
                                    storage, storageCapacity, &privatePath) ||
        mosaicTranslatePrivateAlias(path, "MOSAIC_GUEST_TMPDIR", "MOSAIC_SANDBOX_TEMP_ROOT",
                                    storage, storageCapacity, &privatePath)) return privatePath;
    if (mosaicPathIsNativeSystem(path) || mosaicPathIsNativeRuntime(path)) return path;
    const char* root = mosaicGuestRoot();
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
    static _Thread_local char privateGuestPath[PATH_MAX];
    const char* alias = mosaicGuestAliasFromNative(nativePath, "MOSAIC_GUEST_CACHE",
        "MOSAIC_GUEST_CACHE_NATIVE", privateGuestPath, sizeof(privateGuestPath));
    if (alias == NULL) alias = mosaicGuestAliasFromNative(nativePath, "MOSAIC_GUEST_HOME",
        "MOSAIC_GUEST_HOME_NATIVE", privateGuestPath, sizeof(privateGuestPath));
    if (alias == NULL) alias = mosaicGuestAliasFromNative(nativePath, "MOSAIC_GUEST_TMPDIR",
        "MOSAIC_SANDBOX_TEMP_ROOT", privateGuestPath, sizeof(privateGuestPath));
    if (alias != NULL) return alias;
    const char* root = mosaicGuestRoot();
    if (root == NULL || root[0] != '/') return nativePath;
    const size_t rootLength = strlen(root);
    if (strncmp(nativePath, root, rootLength) != 0 ||
        (nativePath[rootLength] != '\0' && nativePath[rootLength] != '/')) return nativePath;
    const char* guest = nativePath + rootLength;
    return *guest == '\0' ? "/" : guest;
}

static int mosaicSandboxAuthorizeFilesystem(const char* operation, const char* nativePath) {
    if (nativePath == NULL || nativePath[0] != '/') return 1;
    if (mosaicSandboxFastPathDisabled()) return 1;
    if (mosaicSandboxFastPathWouldAllowFilesystem(nativePath, operation)) return 1;
    if (mosaicSandboxFastPathAuditOnly()) {
        fprintf(stderr, "[MosaicSandboxAudit] would deny %s: %s\n", operation, nativePath);
        fflush(stderr);
        return 1;
    }
    return mosaicSandboxPermissionGate(operation, nativePath);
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
typedef __typeof__(&fstatat) MosaicFstatatFn;
typedef __typeof__(&mkdirat) MosaicMkdirAtFn;
typedef __typeof__(&unlinkat) MosaicUnlinkAtFn;
typedef __typeof__(&renameat) MosaicRenameAtFn;
typedef __typeof__(&faccessat) MosaicFaccessAtFn;
typedef __typeof__(&readlinkat) MosaicReadlinkAtFn;
typedef __typeof__(&symlinkat) MosaicSymlinkAtFn;
typedef __typeof__(&linkat) MosaicLinkAtFn;
typedef __typeof__(&fchmodat) MosaicFchmodAtFn;
typedef __typeof__(&utimensat) MosaicUtimensAtFn;
typedef __typeof__(&mkfifoat) MosaicMkfifoAtFn;
typedef __typeof__(&fchownat) MosaicFchownAtFn;
typedef __typeof__(&renamex_np) MosaicRenameXFn;
typedef __typeof__(&renameatx_np) MosaicRenameAtXFn;
typedef __typeof__(&truncate) MosaicTruncateFn;
typedef __typeof__(&utimes) MosaicUtimesFn;
typedef __typeof__(&lutimes) MosaicLutimesFn;
typedef __typeof__(&pathconf) MosaicPathconfFn;
typedef __typeof__(&statfs) MosaicStatfsFn;
typedef __typeof__(&getattrlist) MosaicGetattrlistFn;
typedef __typeof__(&getattrlistat) MosaicGetattrlistAtFn;
typedef __typeof__(&fgetattrlist) MosaicFgetattrlistFn;
typedef __typeof__(&setattrlist) MosaicSetattrlistFn;
typedef __typeof__(&fsetattrlist) MosaicFsetattrlistFn;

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
MOSAIC_NATIVE_FN(MosaicFstatatFn, fstatat)
MOSAIC_NATIVE_FN(MosaicMkdirAtFn, mkdirat)
MOSAIC_NATIVE_FN(MosaicUnlinkAtFn, unlinkat)
MOSAIC_NATIVE_FN(MosaicRenameAtFn, renameat)
MOSAIC_NATIVE_FN(MosaicFaccessAtFn, faccessat)
MOSAIC_NATIVE_FN(MosaicReadlinkAtFn, readlinkat)
MOSAIC_NATIVE_FN(MosaicSymlinkAtFn, symlinkat)
MOSAIC_NATIVE_FN(MosaicLinkAtFn, linkat)
MOSAIC_NATIVE_FN(MosaicFchmodAtFn, fchmodat)
MOSAIC_NATIVE_FN(MosaicUtimensAtFn, utimensat)
MOSAIC_NATIVE_FN(MosaicMkfifoAtFn, mkfifoat)
MOSAIC_NATIVE_FN(MosaicFchownAtFn, fchownat)
MOSAIC_NATIVE_FN(MosaicRenameXFn, renamex_np)
MOSAIC_NATIVE_FN(MosaicRenameAtXFn, renameatx_np)
MOSAIC_NATIVE_FN(MosaicTruncateFn, truncate)
MOSAIC_NATIVE_FN(MosaicUtimesFn, utimes)
MOSAIC_NATIVE_FN(MosaicLutimesFn, lutimes)
MOSAIC_NATIVE_FN(MosaicPathconfFn, pathconf)
MOSAIC_NATIVE_FN(MosaicStatfsFn, statfs)
MOSAIC_NATIVE_FN(MosaicGetattrlistFn, getattrlist)
MOSAIC_NATIVE_FN(MosaicGetattrlistAtFn, getattrlistat)
MOSAIC_NATIVE_FN(MosaicFgetattrlistFn, fgetattrlist)
MOSAIC_NATIVE_FN(MosaicSetattrlistFn, setattrlist)
MOSAIC_NATIVE_FN(MosaicFsetattrlistFn, fsetattrlist)

static const char* mosaicOpenAtPolicyPath(int directoryFD, const char* path,
                                          char* storage, size_t capacity) {
    if (path == NULL || storage == NULL || capacity == 0) return NULL;
    if (path[0] == '/') return mosaicTranslatePath(path, storage, capacity);
    char base[PATH_MAX];
    if (directoryFD == AT_FDCWD) {
        MosaicGetcwdFn nativeGetcwd = mosaic_native_getcwd();
        if (nativeGetcwd == NULL || nativeGetcwd(base, sizeof(base)) == NULL) return NULL;
    } else {
#if defined(F_GETPATH)
        if (fcntl(directoryFD, F_GETPATH, base) != 0) return NULL;
#else
        return NULL;
#endif
    }
    char combined[PATH_MAX];
    const int count = snprintf(combined, sizeof(combined), "%s/%s", base, path);
    if (count <= 0 || (size_t)count >= sizeof(combined)) return NULL;
    if (!mosaicNormalizeGuestAbsolute(combined, storage, capacity)) return NULL;
    return storage;
}

static int mosaicOpenIdentityMatches(const struct stat* expected, const struct stat* actual) {
    return expected != NULL && actual != NULL &&
           expected->st_dev == actual->st_dev && expected->st_ino == actual->st_ino;
}

static int mosaicSplitAbsolutePath(const char* path,
                                   char* parent, size_t parentCapacity,
                                   char* leaf, size_t leafCapacity) {
    if (path == NULL || path[0] != '/' || parent == NULL || leaf == NULL) {
        errno = EINVAL;
        return 0;
    }
    const size_t length = strnlen(path, PATH_MAX);
    if (length == 0 || length >= PATH_MAX) { errno = ENAMETOOLONG; return 0; }
    char copy[PATH_MAX];
    memcpy(copy, path, length + 1);
    while (length > 1 && copy[strlen(copy) - 1] == '/') copy[strlen(copy) - 1] = '\0';
    char* slash = strrchr(copy, '/');
    if (slash == NULL || slash[1] == '\0') { errno = EINVAL; return 0; }
    const char* leafValue = slash + 1;
    if (strcmp(leafValue, ".") == 0 || strcmp(leafValue, "..") == 0) {
        errno = EINVAL;
        return 0;
    }
    const size_t leafLength = strlen(leafValue);
    if (leafLength + 1 > leafCapacity) { errno = ENAMETOOLONG; return 0; }
    memcpy(leaf, leafValue, leafLength + 1);
    if (slash == copy) slash[1] = '\0'; else *slash = '\0';
    const size_t parentLength = strlen(copy);
    if (parentLength + 1 > parentCapacity) { errno = ENAMETOOLONG; return 0; }
    memcpy(parent, copy, parentLength + 1);
    return 1;
}

static int mosaicOpenCanonicalDirectory(const char* canonicalPath) {
    MosaicOpenFn nativeOpen = mosaic_native_open();
    MosaicOpenAtFn nativeOpenAt = mosaic_native_openat();
    if (nativeOpen == NULL || nativeOpenAt == NULL || canonicalPath == NULL || canonicalPath[0] != '/') {
        errno = ENOSYS;
        return -1;
    }
    int directoryFD = nativeOpen("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (directoryFD < 0) return -1;
    if (strcmp(canonicalPath, "/") == 0) return directoryFD;

    char path[PATH_MAX];
    const size_t length = strnlen(canonicalPath, sizeof(path));
    if (length == 0 || length >= sizeof(path)) {
        close(directoryFD);
        errno = ENAMETOOLONG;
        return -1;
    }
    memcpy(path, canonicalPath, length + 1);
    char* save = NULL;
    for (char* component = strtok_r(path + 1, "/", &save);
         component != NULL;
         component = strtok_r(NULL, "/", &save)) {
        if (component[0] == '\0' || strcmp(component, ".") == 0 || strcmp(component, "..") == 0) {
            close(directoryFD);
            errno = EINVAL;
            return -1;
        }
        int nextFD = nativeOpenAt(directoryFD, component,
                                  O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        const int savedErrno = errno;
        close(directoryFD);
        if (nextFD < 0) { errno = savedErrno; return -1; }
        struct stat status;
        if (fstat(nextFD, &status) != 0) {
            const int failure = errno;
            close(nextFD);
            errno = failure;
            return -1;
        }
        if (!S_ISDIR(status.st_mode)) {
            close(nextFD);
            errno = ENOTDIR;
            return -1;
        }
        directoryFD = nextFD;
    }
    return directoryFD;
}

static int mosaicSecureAuthorizedOpen(const char* policyPath,
                                      int flags, mode_t mode, int hasMode) {
    MosaicOpenAtFn nativeOpenAt = mosaic_native_openat();
    MosaicFstatatFn nativeFstatAt = mosaic_native_fstatat();
    MosaicSandboxNativeRealpathFn nativeRealpath = mosaicSandboxFastPathNativeRealpath();
    if (nativeOpenAt == NULL || nativeFstatAt == NULL || nativeRealpath == NULL ||
        policyPath == NULL || policyPath[0] != '/') {
        errno = EPERM;
        return -1;
    }

    const int creates = (flags & O_CREAT) != 0;
    const int writes = (flags & (O_WRONLY | O_RDWR | O_TRUNC | O_APPEND)) != 0;
    char canonicalTarget[PATH_MAX];
    char canonicalParent[PATH_MAX];
    char leaf[PATH_MAX];
    struct stat expected;
    int targetExists = 0;

    struct stat unresolvedLeaf;
    if ((flags & O_NOFOLLOW) != 0 &&
        nativeFstatAt(AT_FDCWD, policyPath, &unresolvedLeaf, AT_SYMLINK_NOFOLLOW) == 0 &&
        S_ISLNK(unresolvedLeaf.st_mode)) {
        errno = ELOOP;
        return -1;
    }

    if (nativeRealpath(policyPath, canonicalTarget) != NULL) {
        targetExists = 1;
        if (!mosaicSplitAbsolutePath(canonicalTarget, canonicalParent, sizeof(canonicalParent),
                                     leaf, sizeof(leaf))) return -1;
    } else {
        const int resolveError = errno;
        if (!creates) { errno = resolveError; return -1; }
        char rawParent[PATH_MAX];
        if (!mosaicSplitAbsolutePath(policyPath, rawParent, sizeof(rawParent),
                                     leaf, sizeof(leaf))) return -1;
        if (nativeRealpath(rawParent, canonicalParent) == NULL) return -1;
        const int count = snprintf(canonicalTarget, sizeof(canonicalTarget), "%s%s%s",
                                   canonicalParent,
                                   strcmp(canonicalParent, "/") == 0 ? "" : "/",
                                   leaf);
        if (count <= 0 || (size_t)count >= sizeof(canonicalTarget)) {
            errno = ENAMETOOLONG;
            return -1;
        }
    }

    int parentFD = mosaicOpenCanonicalDirectory(canonicalParent);
    if (parentFD < 0) return -1;

    if (targetExists) {
        if (nativeFstatAt(parentFD, leaf, &expected, AT_SYMLINK_NOFOLLOW) != 0) {
            const int savedErrno = errno;
            close(parentFD);
            errno = savedErrno;
            return -1;
        }
        if (S_ISLNK(expected.st_mode)) {
            close(parentFD);
            errno = ESTALE;
            return -1;
        }
    }

    if (creates && !mosaicSandboxAuthorizeFilesystem("create", canonicalTarget)) {
        close(parentFD);
        return -1;
    }
    if (!mosaicSandboxAuthorizeFilesystem(writes ? "write" : "read", canonicalTarget)) {
        close(parentFD);
        return -1;
    }
    MOSAIC_PATH_COMPAT_AFTER_AUTHORIZATION(policyPath);

    if (targetExists && creates && (flags & O_EXCL) != 0) {
        close(parentFD);
        errno = EEXIST;
        return -1;
    }

    int secureFlags = flags | O_NOFOLLOW;
    secureFlags &= ~O_TRUNC;
    if (targetExists) secureFlags &= ~(O_CREAT | O_EXCL);
    else secureFlags |= O_CREAT | O_EXCL;

    int fd = hasMode
        ? nativeOpenAt(parentFD, leaf, secureFlags, mode)
        : nativeOpenAt(parentFD, leaf, secureFlags);
    int savedErrno = fd < 0 ? errno : 0;
    if (fd < 0 && !targetExists && savedErrno == EEXIST && (flags & O_EXCL) == 0) {
        close(parentFD);
        return mosaicSecureAuthorizedOpen(policyPath, flags & ~O_CREAT, mode, 0);
    }
    close(parentFD);
    if (fd < 0) { errno = savedErrno; return -1; }

    struct stat opened;
    if (fstat(fd, &opened) != 0) {
        savedErrno = errno;
        close(fd);
        errno = savedErrno;
        return -1;
    }
    if (targetExists && !mosaicOpenIdentityMatches(&expected, &opened)) {
        close(fd);
        errno = ESTALE;
        return -1;
    }
    if ((flags & O_TRUNC) != 0 && ftruncate(fd, 0) != 0) {
        savedErrno = errno;
        close(fd);
        errno = savedErrno;
        return -1;
    }
    return fd;
}

typedef struct {
    int parentFD;
    int exists;
    dev_t device;
    ino_t inode;
    mode_t mode;
    char leaf[PATH_MAX];
    char canonical[PATH_MAX];
} MosaicAnchoredPath;

static void mosaicAnchoredPathClose(MosaicAnchoredPath* path) {
    if (path != NULL && path->parentFD >= 0) {
        close(path->parentFD);
        path->parentFD = -1;
    }
}

static int mosaicAnchorPath(const char* policyPath, int allowMissing,
                            MosaicAnchoredPath* anchored) {
    MosaicFstatatFn nativeFstatAt = mosaic_native_fstatat();
    MosaicSandboxNativeRealpathFn nativeRealpath = mosaicSandboxFastPathNativeRealpath();
    if (policyPath == NULL || policyPath[0] != '/' || anchored == NULL ||
        nativeFstatAt == NULL || nativeRealpath == NULL) {
        errno = EINVAL;
        return 0;
    }
    memset(anchored, 0, sizeof(*anchored));
    anchored->parentFD = -1;

    char rawParent[PATH_MAX];
    char canonicalParent[PATH_MAX];
    if (!mosaicSplitAbsolutePath(policyPath, rawParent, sizeof(rawParent),
                                 anchored->leaf, sizeof(anchored->leaf))) return 0;
    if (nativeRealpath(rawParent, canonicalParent) == NULL) return 0;
    anchored->parentFD = mosaicOpenCanonicalDirectory(canonicalParent);
    if (anchored->parentFD < 0) return 0;

    const int count = snprintf(anchored->canonical, sizeof(anchored->canonical), "%s%s%s",
                               canonicalParent,
                               strcmp(canonicalParent, "/") == 0 ? "" : "/",
                               anchored->leaf);
    if (count <= 0 || (size_t)count >= sizeof(anchored->canonical)) {
        mosaicAnchoredPathClose(anchored);
        errno = ENAMETOOLONG;
        return 0;
    }

    struct stat status;
    if (nativeFstatAt(anchored->parentFD, anchored->leaf, &status, AT_SYMLINK_NOFOLLOW) == 0) {
        anchored->exists = 1;
        anchored->device = status.st_dev;
        anchored->inode = status.st_ino;
        anchored->mode = status.st_mode;
        return 1;
    }
    const int savedErrno = errno;
    if (savedErrno == ENOENT && allowMissing) return 1;
    mosaicAnchoredPathClose(anchored);
    errno = savedErrno;
    return 0;
}

static int mosaicAnchoredPathUnchanged(const MosaicAnchoredPath* anchored) {
    MosaicFstatatFn nativeFstatAt = mosaic_native_fstatat();
    if (anchored == NULL || anchored->parentFD < 0 || nativeFstatAt == NULL) {
        errno = EINVAL;
        return 0;
    }
    struct stat current;
    if (nativeFstatAt(anchored->parentFD, anchored->leaf, &current, AT_SYMLINK_NOFOLLOW) == 0) {
        if (!anchored->exists || current.st_dev != anchored->device || current.st_ino != anchored->inode) {
            errno = ESTALE;
            return 0;
        }
        return 1;
    }
    const int savedErrno = errno;
    if (!anchored->exists && savedErrno == ENOENT) return 1;
    errno = savedErrno == ENOENT ? ESTALE : savedErrno;
    return 0;
}

static int mosaicOpenAnchoredObject(const MosaicAnchoredPath* anchored) {
    MosaicOpenAtFn nativeOpenAt = mosaic_native_openat();
    if (anchored == NULL || anchored->parentFD < 0 || !anchored->exists || nativeOpenAt == NULL) {
        errno = EINVAL;
        return -1;
    }
    int flags = O_RDONLY | O_CLOEXEC | O_NOFOLLOW;
#ifdef O_SYMLINK
    if (S_ISLNK(anchored->mode)) flags |= O_SYMLINK;
#endif
    int fd = nativeOpenAt(anchored->parentFD, anchored->leaf, flags);
    if (fd < 0) return -1;
    struct stat opened;
    if (fstat(fd, &opened) != 0) {
        const int savedErrno = errno;
        close(fd);
        errno = savedErrno;
        return -1;
    }
    if (opened.st_dev != anchored->device || opened.st_ino != anchored->inode) {
        close(fd);
        errno = ESTALE;
        return -1;
    }
    return fd;
}

static int mosaicPrepareAnchoredMutation(const char* policyPath,
                                         const char* operation,
                                         int allowMissing,
                                         MosaicAnchoredPath* anchored) {
    if (!mosaicAnchorPath(policyPath, allowMissing, anchored)) return 0;
    if (!mosaicSandboxAuthorizeFilesystem(operation, anchored->canonical)) {
        mosaicAnchoredPathClose(anchored);
        return 0;
    }
    MOSAIC_PATH_COMPAT_AFTER_AUTHORIZATION(policyPath);
    if (!mosaicAnchoredPathUnchanged(anchored)) {
        mosaicAnchoredPathClose(anchored);
        return 0;
    }
    return 1;
}

static int mosaicPrepareAnchoredFollowingMutation(const char* policyPath,
                                                  const char* operation,
                                                  MosaicAnchoredPath* anchored) {
    MosaicSandboxNativeRealpathFn nativeRealpath = mosaicSandboxFastPathNativeRealpath();
    if (nativeRealpath == NULL) { errno = ENOSYS; return 0; }
    char resolved[PATH_MAX];
    if (nativeRealpath(policyPath, resolved) == NULL) return 0;
    return mosaicPrepareAnchoredMutation(resolved, operation, 0, anchored);
}


static int mosaicSecureRename(const char* fromPolicy, const char* toPolicy,
                              unsigned int flags, int extended) {
    MosaicRenameAtFn nativeRenameAt = mosaic_native_renameat();
    MosaicRenameAtXFn nativeRenameAtX = mosaic_native_renameatx_np();
    if ((!extended && nativeRenameAt == NULL) || (extended && nativeRenameAtX == NULL)) {
        errno = ENOSYS;
        return -1;
    }
    MosaicAnchoredPath fromAnchor, toAnchor;
    if (!mosaicAnchorPath(fromPolicy, 0, &fromAnchor)) return -1;
    if (!mosaicAnchorPath(toPolicy, 1, &toAnchor)) {
        mosaicAnchoredPathClose(&fromAnchor);
        return -1;
    }
    if (!mosaicSandboxAuthorizeFilesystem("rename", fromAnchor.canonical) ||
        !mosaicSandboxAuthorizeFilesystem("rename", toAnchor.canonical)) {
        mosaicAnchoredPathClose(&fromAnchor);
        mosaicAnchoredPathClose(&toAnchor);
        return -1;
    }
    MOSAIC_PATH_COMPAT_AFTER_AUTHORIZATION(fromPolicy);
    if (!mosaicAnchoredPathUnchanged(&fromAnchor) || !mosaicAnchoredPathUnchanged(&toAnchor)) {
        mosaicAnchoredPathClose(&fromAnchor);
        mosaicAnchoredPathClose(&toAnchor);
        return -1;
    }
    int result = extended
        ? nativeRenameAtX(fromAnchor.parentFD, fromAnchor.leaf,
                          toAnchor.parentFD, toAnchor.leaf, flags)
        : nativeRenameAt(fromAnchor.parentFD, fromAnchor.leaf,
                         toAnchor.parentFD, toAnchor.leaf);
    const int savedErrno = errno;
    mosaicAnchoredPathClose(&fromAnchor);
    mosaicAnchoredPathClose(&toAnchor);
    errno = savedErrno;
    return result;
}

static int mosaicSecureHardLink(const char* fromPolicy, const char* toPolicy, int flags) {
    MosaicLinkAtFn nativeLinkAt = mosaic_native_linkat();
    MosaicSandboxNativeRealpathFn nativeRealpath = mosaicSandboxFastPathNativeRealpath();
    if (nativeLinkAt == NULL || nativeRealpath == NULL) { errno = ENOSYS; return -1; }
    char resolvedSource[PATH_MAX];
    const char* sourcePolicy = fromPolicy;
    int effectiveFlags = flags;
#ifdef AT_SYMLINK_FOLLOW
    if ((flags & AT_SYMLINK_FOLLOW) != 0) {
        if (nativeRealpath(fromPolicy, resolvedSource) == NULL) return -1;
        sourcePolicy = resolvedSource;
        effectiveFlags &= ~AT_SYMLINK_FOLLOW;
    }
#endif
    MosaicAnchoredPath fromAnchor, toAnchor;
    if (!mosaicAnchorPath(sourcePolicy, 0, &fromAnchor)) return -1;
    if (!mosaicAnchorPath(toPolicy, 1, &toAnchor)) {
        mosaicAnchoredPathClose(&fromAnchor);
        return -1;
    }
    if (!mosaicSandboxAuthorizeFilesystem("link", fromAnchor.canonical) ||
        !mosaicSandboxAuthorizeFilesystem("link", toAnchor.canonical)) {
        mosaicAnchoredPathClose(&fromAnchor);
        mosaicAnchoredPathClose(&toAnchor);
        return -1;
    }
    MOSAIC_PATH_COMPAT_AFTER_AUTHORIZATION(fromPolicy);
    if (!mosaicAnchoredPathUnchanged(&fromAnchor) || !mosaicAnchoredPathUnchanged(&toAnchor)) {
        mosaicAnchoredPathClose(&fromAnchor);
        mosaicAnchoredPathClose(&toAnchor);
        return -1;
    }
    const int result = nativeLinkAt(fromAnchor.parentFD, fromAnchor.leaf,
                                    toAnchor.parentFD, toAnchor.leaf, effectiveFlags);
    const int savedErrno = errno;
    mosaicAnchoredPathClose(&fromAnchor);
    mosaicAnchoredPathClose(&toAnchor);
    errno = savedErrno;
    return result;
}

static int mosaicSecureSymlinkCreate(const char* actualTarget, const char* linkPolicy) {
    MosaicSymlinkAtFn nativeSymlinkAt = mosaic_native_symlinkat();
    if (nativeSymlinkAt == NULL) { errno = ENOSYS; return -1; }
    MosaicAnchoredPath linkAnchor;
    if (!mosaicAnchorPath(linkPolicy, 1, &linkAnchor)) return -1;
    if (!mosaicSandboxAuthorizeFilesystem("symlink", linkAnchor.canonical)) {
        mosaicAnchoredPathClose(&linkAnchor);
        return -1;
    }
    if (actualTarget != NULL && actualTarget[0] == '/' &&
        !mosaicSandboxAuthorizeFilesystem("symlink", actualTarget)) {
        mosaicAnchoredPathClose(&linkAnchor);
        return -1;
    }
    MOSAIC_PATH_COMPAT_AFTER_AUTHORIZATION(linkPolicy);
    if (!mosaicAnchoredPathUnchanged(&linkAnchor)) {
        mosaicAnchoredPathClose(&linkAnchor);
        return -1;
    }
    const int result = nativeSymlinkAt(actualTarget, linkAnchor.parentFD, linkAnchor.leaf);
    const int savedErrno = errno;
    mosaicAnchoredPathClose(&linkAnchor);
    errno = savedErrno;
    return result;
}


__attribute__((used, visibility("default")))
int open(const char* path, int flags, ...) {
    MosaicOpenFn native = mosaic_native_open();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char translated[PATH_MAX];
    const char* actual = mosaicTranslatePath(path, translated, sizeof(translated));
    if (actual == NULL) return -1;

    mode_t mode = 0;
    const int hasMode = (flags & O_CREAT) != 0;
    if (hasMode) {
        va_list args;
        va_start(args, flags);
        mode = (mode_t)va_arg(args, int);
        va_end(args);
    }
    if (mosaicSandboxFastPathDisabled())
        return hasMode ? native(actual, flags, mode) : native(actual, flags);

    char policyStorage[PATH_MAX];
    const char* policyPath = path != NULL && path[0] == '/'
        ? actual
        : mosaicOpenAtPolicyPath(AT_FDCWD, path, policyStorage, sizeof(policyStorage));
    if (policyPath == NULL) { errno = EPERM; return -1; }
    return mosaicSecureAuthorizedOpen(policyPath, flags, mode, hasMode);
}

__attribute__((used, visibility("default")))
int openat(int directoryFD, const char* path, int flags, ...) {
    MosaicOpenAtFn native = mosaic_native_openat();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char translated[PATH_MAX];
    const char* actual = path != NULL && path[0] == '/'
        ? mosaicTranslatePath(path, translated, sizeof(translated)) : path;
    if (actual == NULL) return -1;

    mode_t mode = 0;
    const int hasMode = (flags & O_CREAT) != 0;
    if (hasMode) {
        va_list args;
        va_start(args, flags);
        mode = (mode_t)va_arg(args, int);
        va_end(args);
    }
    if (mosaicSandboxFastPathDisabled())
        return hasMode ? native(directoryFD, actual, flags, mode) : native(directoryFD, actual, flags);

    char policyStorage[PATH_MAX];
    const char* policyPath = mosaicOpenAtPolicyPath(directoryFD, path,
        policyStorage, sizeof(policyStorage));
    if (policyPath == NULL) { errno = EPERM; return -1; }
    return mosaicSecureAuthorizedOpen(policyPath, flags, mode, hasMode);
}

static int mosaicFopenFlags(const char* mode, int* flagsOut) {
    if (mode == NULL || mode[0] == '\0' || flagsOut == NULL) { errno = EINVAL; return 0; }
    int flags = 0;
    switch (mode[0]) {
        case 'r': flags = O_RDONLY; break;
        case 'w': flags = O_WRONLY | O_CREAT | O_TRUNC; break;
        case 'a': flags = O_WRONLY | O_CREAT | O_APPEND; break;
        default: errno = EINVAL; return 0;
    }
    int plus = 0;
    for (const char* cursor = mode + 1; *cursor != '\0'; ++cursor) {
        switch (*cursor) {
            case '+': plus = 1; break;
            case 'b': break;
            case 'x':
                if ((flags & O_CREAT) == 0) { errno = EINVAL; return 0; }
                flags |= O_EXCL;
                break;
#ifdef O_CLOEXEC
            case 'e': flags |= O_CLOEXEC; break;
#endif
            default: errno = EINVAL; return 0;
        }
    }
    if (plus) {
        flags &= ~O_ACCMODE;
        flags |= O_RDWR;
    }
    *flagsOut = flags;
    return 1;
}

__attribute__((used, visibility("default")))
FILE* fopen(const char* path, const char* mode) {
    MosaicFopenFn native = mosaic_native_fopen();
    if (native == NULL) { errno = ENOSYS; return NULL; }
    char translated[PATH_MAX];
    const char* actual = mosaicTranslatePath(path, translated, sizeof(translated));
    if (actual == NULL) return NULL;
    if (mosaicSandboxFastPathDisabled()) return native(actual, mode);

    int flags = 0;
    if (!mosaicFopenFlags(mode, &flags)) return NULL;
    char policyStorage[PATH_MAX];
    const char* policyPath = path != NULL && path[0] == '/'
        ? actual
        : mosaicOpenAtPolicyPath(AT_FDCWD, path, policyStorage, sizeof(policyStorage));
    if (policyPath == NULL) { errno = EPERM; return NULL; }
    int fd = mosaicSecureAuthorizedOpen(policyPath, flags, 0666, (flags & O_CREAT) != 0);
    if (fd < 0) return NULL;
    FILE* stream = fdopen(fd, mode);
    if (stream == NULL) {
        const int savedErrno = errno;
        close(fd);
        errno = savedErrno;
        return NULL;
    }
    return stream;
}

__attribute__((used, visibility("default")))
DIR* opendir(const char* path) {
    MosaicOpendirFn native = mosaic_native_opendir();
    if (native == NULL) { errno = ENOSYS; return NULL; }
    char translated[PATH_MAX];
    const char* actual = mosaicTranslatePath(path, translated, sizeof(translated));
    if (actual == NULL) return NULL;
    if (mosaicSandboxFastPathDisabled()) return native(actual);

    char policyStorage[PATH_MAX];
    const char* policyPath = path != NULL && path[0] == '/'
        ? actual
        : mosaicOpenAtPolicyPath(AT_FDCWD, path, policyStorage, sizeof(policyStorage));
    if (policyPath == NULL) { errno = EPERM; return NULL; }
    int fd = mosaicSecureAuthorizedOpen(policyPath, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0, 0);
    if (fd < 0) return NULL;
    DIR* directory = fdopendir(fd);
    if (directory == NULL) {
        const int savedErrno = errno;
        close(fd);
        errno = savedErrno;
        return NULL;
    }
    return directory;
}

#define MOSAIC_ONE_PATH_WRAPPER(name, type, args, callargs, permissionOperation) \
    __attribute__((used, visibility("default"))) \
    int name args { \
        type native = mosaic_native_##name(); \
        if (native == NULL) { errno = ENOSYS; return -1; } \
        char translated[PATH_MAX]; \
        const char* actual = mosaicTranslatePath(path, translated, sizeof(translated)); \
        if (actual == NULL || !mosaicSandboxAuthorizeFilesystem(permissionOperation, actual)) return -1; \
        MOSAIC_PATH_COMPAT_AFTER_AUTHORIZATION(actual); \
        return native callargs; \
    }

MOSAIC_ONE_PATH_WRAPPER(access, MosaicAccessFn, (const char* path, int mode), (actual, mode), "metadata")
__attribute__((used, visibility("default")))
int chdir(const char* path) {
    MosaicChdirFn native = mosaic_native_chdir();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char translated[PATH_MAX];
    const char* actual = mosaicTranslatePath(path, translated, sizeof(translated));
    if (actual == NULL) return -1;
    if (mosaicSandboxFastPathDisabled()) return native(actual);
    char policyStorage[PATH_MAX];
    const char* policy = path != NULL && path[0] == '/' ? actual
        : mosaicOpenAtPolicyPath(AT_FDCWD, path, policyStorage, sizeof(policyStorage));
    MosaicAnchoredPath anchored;
    if (policy == NULL || !mosaicPrepareAnchoredFollowingMutation(policy, "metadata", &anchored))
        return -1;
    int fd = mosaicOpenAnchoredObject(&anchored);
    mosaicAnchoredPathClose(&anchored);
    if (fd < 0) return -1;
    const int result = fchdir(fd);
    const int savedErrno = result != 0 ? errno : 0;
    close(fd);
    if (result != 0) errno = savedErrno;
    return result;
}
__attribute__((used, visibility("default")))
int stat(const char* path, struct stat* status) {
    MosaicStatFn native = mosaic_native_stat();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char translated[PATH_MAX];
    const char* actual = mosaicTranslatePath(path, translated, sizeof(translated));
    if (actual == NULL) return -1;
    if (mosaicSandboxFastPathDisabled()) return native(actual, status);
    char policyStorage[PATH_MAX];
    const char* policy = path != NULL && path[0] == '/' ? actual
        : mosaicOpenAtPolicyPath(AT_FDCWD, path, policyStorage, sizeof(policyStorage));
    MosaicAnchoredPath anchored;
    if (policy == NULL || !mosaicPrepareAnchoredFollowingMutation(policy, "metadata", &anchored))
        return -1;
    int fd = mosaicOpenAnchoredObject(&anchored);
    mosaicAnchoredPathClose(&anchored);
    if (fd < 0) return -1;
    const int result = fstat(fd, status);
    const int savedErrno = result != 0 ? errno : 0;
    close(fd);
    if (result != 0) errno = savedErrno;
    return result;
}

__attribute__((used, visibility("default")))
int lstat(const char* path, struct stat* status) {
    MosaicLstatFn native = mosaic_native_lstat();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char translated[PATH_MAX];
    const char* actual = mosaicTranslatePath(path, translated, sizeof(translated));
    if (actual == NULL) return -1;
    if (mosaicSandboxFastPathDisabled()) return native(actual, status);
    char policyStorage[PATH_MAX];
    const char* policy = path != NULL && path[0] == '/' ? actual
        : mosaicOpenAtPolicyPath(AT_FDCWD, path, policyStorage, sizeof(policyStorage));
    MosaicAnchoredPath anchored;
    if (policy == NULL || !mosaicPrepareAnchoredMutation(policy, "metadata", 0, &anchored))
        return -1;
    int fd = mosaicOpenAnchoredObject(&anchored);
    mosaicAnchoredPathClose(&anchored);
    if (fd < 0) return -1;
    const int result = fstat(fd, status);
    const int savedErrno = result != 0 ? errno : 0;
    close(fd);
    if (result != 0) errno = savedErrno;
    return result;
}
__attribute__((used, visibility("default")))
int unlink(const char* path) {
    MosaicUnlinkFn native = mosaic_native_unlink();
    MosaicUnlinkAtFn nativeAt = mosaic_native_unlinkat();
    if (native == NULL || nativeAt == NULL) { errno = ENOSYS; return -1; }
    char translated[PATH_MAX];
    const char* actual = mosaicTranslatePath(path, translated, sizeof(translated));
    if (actual == NULL) return -1;
    if (mosaicSandboxFastPathDisabled()) return native(actual);
    char policyStorage[PATH_MAX];
    const char* policy = path != NULL && path[0] == '/' ? actual
        : mosaicOpenAtPolicyPath(AT_FDCWD, path, policyStorage, sizeof(policyStorage));
    MosaicAnchoredPath anchored;
    if (policy == NULL || !mosaicPrepareAnchoredMutation(policy, "remove", 0, &anchored)) return -1;
    int result = nativeAt(anchored.parentFD, anchored.leaf, 0);
    const int savedErrno = errno;
    mosaicAnchoredPathClose(&anchored);
    errno = savedErrno;
    return result;
}

__attribute__((used, visibility("default")))
int mkdir(const char* path, mode_t mode) {
    MosaicMkdirFn native = mosaic_native_mkdir();
    MosaicMkdirAtFn nativeAt = mosaic_native_mkdirat();
    if (native == NULL || nativeAt == NULL) { errno = ENOSYS; return -1; }
    char translated[PATH_MAX];
    const char* actual = mosaicTranslatePath(path, translated, sizeof(translated));
    if (actual == NULL) return -1;
    if (mosaicSandboxFastPathDisabled()) return native(actual, mode);
    char policyStorage[PATH_MAX];
    const char* policy = path != NULL && path[0] == '/' ? actual
        : mosaicOpenAtPolicyPath(AT_FDCWD, path, policyStorage, sizeof(policyStorage));
    MosaicAnchoredPath anchored;
    if (policy == NULL || !mosaicPrepareAnchoredMutation(policy, "mkdir", 1, &anchored)) return -1;
    int result = nativeAt(anchored.parentFD, anchored.leaf, mode);
    const int savedErrno = errno;
    mosaicAnchoredPathClose(&anchored);
    errno = savedErrno;
    return result;
}

__attribute__((used, visibility("default")))
int rmdir(const char* path) {
    MosaicRmdirFn native = mosaic_native_rmdir();
    MosaicUnlinkAtFn nativeAt = mosaic_native_unlinkat();
    if (native == NULL || nativeAt == NULL) { errno = ENOSYS; return -1; }
    char translated[PATH_MAX];
    const char* actual = mosaicTranslatePath(path, translated, sizeof(translated));
    if (actual == NULL) return -1;
    if (mosaicSandboxFastPathDisabled()) return native(actual);
    char policyStorage[PATH_MAX];
    const char* policy = path != NULL && path[0] == '/' ? actual
        : mosaicOpenAtPolicyPath(AT_FDCWD, path, policyStorage, sizeof(policyStorage));
    MosaicAnchoredPath anchored;
    if (policy == NULL || !mosaicPrepareAnchoredMutation(policy, "remove", 0, &anchored)) return -1;
    int result = nativeAt(anchored.parentFD, anchored.leaf, AT_REMOVEDIR);
    const int savedErrno = errno;
    mosaicAnchoredPathClose(&anchored);
    errno = savedErrno;
    return result;
}
__attribute__((used, visibility("default")))
int chmod(const char* path, mode_t mode) {
    MosaicChmodFn native = mosaic_native_chmod();
    MosaicFchmodAtFn nativeAt = mosaic_native_fchmodat();
    if (native == NULL || nativeAt == NULL) { errno = ENOSYS; return -1; }
    char translated[PATH_MAX];
    const char* actual = mosaicTranslatePath(path, translated, sizeof(translated));
    if (actual == NULL) return -1;
    if (mosaicSandboxFastPathDisabled()) return native(actual, mode);
    char policyStorage[PATH_MAX];
    const char* policy = path != NULL && path[0] == '/' ? actual
        : mosaicOpenAtPolicyPath(AT_FDCWD, path, policyStorage, sizeof(policyStorage));
    MosaicAnchoredPath anchored;
    if (policy == NULL || !mosaicPrepareAnchoredFollowingMutation(policy, "chmod", &anchored)) return -1;
    int result = nativeAt(anchored.parentFD, anchored.leaf, mode, 0);
    const int savedErrno = errno;
    mosaicAnchoredPathClose(&anchored);
    errno = savedErrno;
    return result;
}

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
    if (mosaicSandboxFastPathDisabled()) return native(actualFrom, actualTo);
    char fromPolicyStorage[PATH_MAX], toPolicyStorage[PATH_MAX];
    const char* fromPolicy = from != NULL && from[0] == '/' ? actualFrom
        : mosaicOpenAtPolicyPath(AT_FDCWD, from, fromPolicyStorage, sizeof(fromPolicyStorage));
    const char* toPolicy = to != NULL && to[0] == '/' ? actualTo
        : mosaicOpenAtPolicyPath(AT_FDCWD, to, toPolicyStorage, sizeof(toPolicyStorage));
    if (fromPolicy == NULL || toPolicy == NULL) { errno = EPERM; return -1; }
    return mosaicSecureRename(fromPolicy, toPolicy, 0, 0);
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
    if (mosaicSandboxFastPathDisabled()) return native(actualTarget, actualLink);
    char policyStorage[PATH_MAX];
    const char* linkPolicy = linkPath != NULL && linkPath[0] == '/' ? actualLink
        : mosaicOpenAtPolicyPath(AT_FDCWD, linkPath, policyStorage, sizeof(policyStorage));
    if (linkPolicy == NULL) { errno = EPERM; return -1; }
    return mosaicSecureSymlinkCreate(actualTarget, linkPolicy);
}

__attribute__((used, visibility("default")))
int link(const char* target, const char* linkPath) {
    MosaicLinkFn native = mosaic_native_link();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char targetStorage[PATH_MAX], linkStorage[PATH_MAX];
    const char* actualTarget = mosaicTranslatePath(target, targetStorage, sizeof(targetStorage));
    const char* actualLink = mosaicTranslatePath(linkPath, linkStorage, sizeof(linkStorage));
    if (actualTarget == NULL || actualLink == NULL) return -1;
    if (mosaicSandboxFastPathDisabled()) return native(actualTarget, actualLink);
    char targetPolicyStorage[PATH_MAX], linkPolicyStorage[PATH_MAX];
    const char* targetPolicy = target != NULL && target[0] == '/' ? actualTarget
        : mosaicOpenAtPolicyPath(AT_FDCWD, target, targetPolicyStorage, sizeof(targetPolicyStorage));
    const char* linkPolicy = linkPath != NULL && linkPath[0] == '/' ? actualLink
        : mosaicOpenAtPolicyPath(AT_FDCWD, linkPath, linkPolicyStorage, sizeof(linkPolicyStorage));
    if (targetPolicy == NULL || linkPolicy == NULL) { errno = EPERM; return -1; }
    return mosaicSecureHardLink(targetPolicy, linkPolicy, 0);
}

__attribute__((used, visibility("default")))
ssize_t readlink(const char* path, char* buffer, size_t capacity) {
    MosaicReadlinkFn native = mosaic_native_readlink();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char pathStorage[PATH_MAX], nativeTarget[PATH_MAX];
    const char* actual = mosaicTranslatePath(path, pathStorage, sizeof(pathStorage));
    if (actual == NULL || !mosaicSandboxAuthorizeFilesystem("metadata", actual)) return -1;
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
    if (mosaicSandboxFastPathDisabled()) return native(actual, resolved);
    char policyStorage[PATH_MAX];
    const char* policy = path != NULL && path[0] == '/' ? actual
        : mosaicOpenAtPolicyPath(AT_FDCWD, path, policyStorage, sizeof(policyStorage));
    MosaicAnchoredPath anchored;
    if (policy == NULL || !mosaicPrepareAnchoredFollowingMutation(policy, "metadata", &anchored))
        return NULL;
    int fd = mosaicOpenAnchoredObject(&anchored);
    mosaicAnchoredPathClose(&anchored);
    if (fd < 0) return NULL;
    char nativeResult[PATH_MAX];
#if defined(F_GETPATH)
    if (fcntl(fd, F_GETPATH, nativeResult) != 0) {
        const int savedErrno = errno;
        close(fd);
        errno = savedErrno;
        return NULL;
    }
#else
    close(fd);
    errno = ENOTSUP;
    return NULL;
#endif
    close(fd);
    const char* guest = mosaicGuestPathFromNative(nativeResult);
    if (resolved == NULL) return strdup(guest);
    const size_t length = strlen(guest) + 1;
    if (length > PATH_MAX) { errno = ENAMETOOLONG; return NULL; }
    memcpy(resolved, guest, length);
    return resolved;
}
static const char* mosaicAtArgument(const char* path, char* storage, size_t capacity) {
    if (path == NULL) { errno = EFAULT; return NULL; }
    return path[0] == '/' ? mosaicTranslatePath(path, storage, capacity) : path;
}

static int mosaicAuthorizeAt(int directoryFD, const char* path, const char* operation) {
    char policyPath[PATH_MAX];
    const char* policy = mosaicOpenAtPolicyPath(directoryFD, path, policyPath, sizeof(policyPath));
    if (policy != NULL) return mosaicSandboxAuthorizeFilesystem(operation, policy);
    if (mosaicSandboxFastPathDisabled()) return 1;
    if (mosaicSandboxFastPathAuditOnly()) {
        fprintf(stderr, "[MosaicSandboxAudit] unresolved dirfd path for %s\n",
                operation != NULL ? operation : "access");
        fflush(stderr);
        return 1;
    }
    errno = EPERM;
    return 0;
}

__attribute__((used, visibility("default")))
int fstatat(int directoryFD, const char* path, struct stat* status, int flags) {
    MosaicFstatatFn native = mosaic_native_fstatat();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char storage[PATH_MAX];
    const char* actual = mosaicAtArgument(path, storage, sizeof(storage));
    if (actual == NULL || !mosaicAuthorizeAt(directoryFD, path, "read")) return -1;
    return native(directoryFD, actual, status, flags);
}

__attribute__((used, visibility("default")))
int faccessat(int directoryFD, const char* path, int mode, int flags) {
    MosaicFaccessAtFn native = mosaic_native_faccessat();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char storage[PATH_MAX];
    const char* actual = mosaicAtArgument(path, storage, sizeof(storage));
    if (actual == NULL || !mosaicAuthorizeAt(directoryFD, path, "read")) return -1;
    return native(directoryFD, actual, mode, flags);
}

__attribute__((used, visibility("default")))
int mkdirat(int directoryFD, const char* path, mode_t mode) {
    MosaicMkdirAtFn native = mosaic_native_mkdirat();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char storage[PATH_MAX];
    const char* actual = mosaicAtArgument(path, storage, sizeof(storage));
    if (actual == NULL) return -1;
    if (mosaicSandboxFastPathDisabled()) return native(directoryFD, actual, mode);
    char policyStorage[PATH_MAX];
    const char* policy = mosaicOpenAtPolicyPath(directoryFD, path, policyStorage, sizeof(policyStorage));
    MosaicAnchoredPath anchored;
    if (policy == NULL || !mosaicPrepareAnchoredMutation(policy, "mkdir", 1, &anchored)) return -1;
    int result = native(anchored.parentFD, anchored.leaf, mode);
    const int savedErrno = errno;
    mosaicAnchoredPathClose(&anchored);
    errno = savedErrno;
    return result;
}

__attribute__((used, visibility("default")))
int unlinkat(int directoryFD, const char* path, int flags) {
    MosaicUnlinkAtFn native = mosaic_native_unlinkat();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char storage[PATH_MAX];
    const char* actual = mosaicAtArgument(path, storage, sizeof(storage));
    if (actual == NULL) return -1;
    if (mosaicSandboxFastPathDisabled()) return native(directoryFD, actual, flags);
    char policyStorage[PATH_MAX];
    const char* policy = mosaicOpenAtPolicyPath(directoryFD, path, policyStorage, sizeof(policyStorage));
    MosaicAnchoredPath anchored;
    if (policy == NULL || !mosaicPrepareAnchoredMutation(policy, "remove", 0, &anchored)) return -1;
    int result = native(anchored.parentFD, anchored.leaf, flags);
    const int savedErrno = errno;
    mosaicAnchoredPathClose(&anchored);
    errno = savedErrno;
    return result;
}

__attribute__((used, visibility("default")))
int fchmodat(int directoryFD, const char* path, mode_t mode, int flags) {
    MosaicFchmodAtFn native = mosaic_native_fchmodat();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char storage[PATH_MAX];
    const char* actual = mosaicAtArgument(path, storage, sizeof(storage));
    if (actual == NULL) return -1;
    if (mosaicSandboxFastPathDisabled()) return native(directoryFD, actual, mode, flags);
    char policyStorage[PATH_MAX];
    const char* policy = mosaicOpenAtPolicyPath(directoryFD, path, policyStorage, sizeof(policyStorage));
    MosaicAnchoredPath anchored;
    int prepared = 0;
#ifdef AT_SYMLINK_NOFOLLOW
    if ((flags & AT_SYMLINK_NOFOLLOW) != 0)
        prepared = policy != NULL && mosaicPrepareAnchoredMutation(policy, "chmod", 0, &anchored);
    else
#endif
        prepared = policy != NULL && mosaicPrepareAnchoredFollowingMutation(policy, "chmod", &anchored);
    if (!prepared) return -1;
    int result = native(anchored.parentFD, anchored.leaf, mode, flags);
    const int savedErrno = errno;
    mosaicAnchoredPathClose(&anchored);
    errno = savedErrno;
    return result;
}

__attribute__((used, visibility("default")))
int fchownat(int directoryFD, const char* path, uid_t owner, gid_t group, int flags) {
    MosaicFchownAtFn native = mosaic_native_fchownat();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char storage[PATH_MAX];
    const char* actual = mosaicAtArgument(path, storage, sizeof(storage));
    if (actual == NULL) return -1;
    if (mosaicSandboxFastPathDisabled()) return native(directoryFD, actual, owner, group, flags);
    char policyStorage[PATH_MAX];
    const char* policy = mosaicOpenAtPolicyPath(directoryFD, path, policyStorage, sizeof(policyStorage));
    MosaicAnchoredPath anchored;
    int prepared = 0;
#ifdef AT_SYMLINK_NOFOLLOW
    if ((flags & AT_SYMLINK_NOFOLLOW) != 0)
        prepared = policy != NULL && mosaicPrepareAnchoredMutation(policy, "write", 0, &anchored);
    else
#endif
        prepared = policy != NULL && mosaicPrepareAnchoredFollowingMutation(policy, "write", &anchored);
    if (!prepared) return -1;
    int result = native(anchored.parentFD, anchored.leaf, owner, group, flags);
    const int savedErrno = errno;
    mosaicAnchoredPathClose(&anchored);
    errno = savedErrno;
    return result;
}

__attribute__((used, visibility("default")))
int mkfifoat(int directoryFD, const char* path, mode_t mode) {
    MosaicMkfifoAtFn native = mosaic_native_mkfifoat();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char storage[PATH_MAX];
    const char* actual = mosaicAtArgument(path, storage, sizeof(storage));
    if (actual == NULL) return -1;
    if (mosaicSandboxFastPathDisabled()) return native(directoryFD, actual, mode);
    char policyStorage[PATH_MAX];
    const char* policy = mosaicOpenAtPolicyPath(directoryFD, path, policyStorage, sizeof(policyStorage));
    MosaicAnchoredPath anchored;
    if (policy == NULL || !mosaicPrepareAnchoredMutation(policy, "create", 1, &anchored)) return -1;
    int result = native(anchored.parentFD, anchored.leaf, mode);
    const int savedErrno = errno;
    mosaicAnchoredPathClose(&anchored);
    errno = savedErrno;
    return result;
}

__attribute__((used, visibility("default")))
int utimensat(int directoryFD, const char* path, const struct timespec times[2], int flags) {
    MosaicUtimensAtFn native = mosaic_native_utimensat();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char storage[PATH_MAX];
    const char* actual = mosaicAtArgument(path, storage, sizeof(storage));
    if (actual == NULL) return -1;
    if (mosaicSandboxFastPathDisabled()) return native(directoryFD, actual, times, flags);
    char policyStorage[PATH_MAX];
    const char* policy = mosaicOpenAtPolicyPath(directoryFD, path, policyStorage, sizeof(policyStorage));
    MosaicAnchoredPath anchored;
    int prepared = 0;
#ifdef AT_SYMLINK_NOFOLLOW
    if ((flags & AT_SYMLINK_NOFOLLOW) != 0)
        prepared = policy != NULL && mosaicPrepareAnchoredMutation(policy, "write", 0, &anchored);
    else
#endif
        prepared = policy != NULL && mosaicPrepareAnchoredFollowingMutation(policy, "write", &anchored);
    if (!prepared) return -1;
    int result = native(anchored.parentFD, anchored.leaf, times, flags);
    const int savedErrno = errno;
    mosaicAnchoredPathClose(&anchored);
    errno = savedErrno;
    return result;
}

__attribute__((used, visibility("default")))
int renameat(int fromFD, const char* from, int toFD, const char* to) {
    MosaicRenameAtFn native = mosaic_native_renameat();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char fromStorage[PATH_MAX], toStorage[PATH_MAX];
    const char* actualFrom = mosaicAtArgument(from, fromStorage, sizeof(fromStorage));
    const char* actualTo = mosaicAtArgument(to, toStorage, sizeof(toStorage));
    if (actualFrom == NULL || actualTo == NULL) return -1;
    if (mosaicSandboxFastPathDisabled()) return native(fromFD, actualFrom, toFD, actualTo);
    char fromPolicyStorage[PATH_MAX], toPolicyStorage[PATH_MAX];
    const char* fromPolicy = mosaicOpenAtPolicyPath(fromFD, from, fromPolicyStorage, sizeof(fromPolicyStorage));
    const char* toPolicy = mosaicOpenAtPolicyPath(toFD, to, toPolicyStorage, sizeof(toPolicyStorage));
    if (fromPolicy == NULL || toPolicy == NULL) { errno = EPERM; return -1; }
    return mosaicSecureRename(fromPolicy, toPolicy, 0, 0);
}

__attribute__((used, visibility("default")))
int renameatx_np(int fromFD, const char* from, int toFD, const char* to, unsigned int flags) {
    MosaicRenameAtXFn native = mosaic_native_renameatx_np();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char fromStorage[PATH_MAX], toStorage[PATH_MAX];
    const char* actualFrom = mosaicAtArgument(from, fromStorage, sizeof(fromStorage));
    const char* actualTo = mosaicAtArgument(to, toStorage, sizeof(toStorage));
    if (actualFrom == NULL || actualTo == NULL) return -1;
    if (mosaicSandboxFastPathDisabled()) return native(fromFD, actualFrom, toFD, actualTo, flags);
    char fromPolicyStorage[PATH_MAX], toPolicyStorage[PATH_MAX];
    const char* fromPolicy = mosaicOpenAtPolicyPath(fromFD, from, fromPolicyStorage, sizeof(fromPolicyStorage));
    const char* toPolicy = mosaicOpenAtPolicyPath(toFD, to, toPolicyStorage, sizeof(toPolicyStorage));
    if (fromPolicy == NULL || toPolicy == NULL) { errno = EPERM; return -1; }
    return mosaicSecureRename(fromPolicy, toPolicy, flags, 1);
}

__attribute__((used, visibility("default")))
int renamex_np(const char* from, const char* to, unsigned int flags) {
    MosaicRenameXFn native = mosaic_native_renamex_np();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char fromStorage[PATH_MAX], toStorage[PATH_MAX];
    const char* actualFrom = mosaicTranslatePath(from, fromStorage, sizeof(fromStorage));
    const char* actualTo = mosaicTranslatePath(to, toStorage, sizeof(toStorage));
    if (actualFrom == NULL || actualTo == NULL) return -1;
    if (mosaicSandboxFastPathDisabled()) return native(actualFrom, actualTo, flags);
    return mosaicSecureRename(actualFrom, actualTo, flags, 1);
}

__attribute__((used, visibility("default")))
int symlinkat(const char* target, int directoryFD, const char* linkPath) {
    MosaicSymlinkAtFn native = mosaic_native_symlinkat();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char targetStorage[PATH_MAX], linkStorage[PATH_MAX];
    const char* actualTarget = target != NULL && target[0] == '/'
        ? mosaicTranslatePath(target, targetStorage, sizeof(targetStorage)) : target;
    const char* actualLink = mosaicAtArgument(linkPath, linkStorage, sizeof(linkStorage));
    if (actualTarget == NULL || actualLink == NULL) return -1;
    if (mosaicSandboxFastPathDisabled()) return native(actualTarget, directoryFD, actualLink);
    char linkPolicyStorage[PATH_MAX];
    const char* linkPolicy = mosaicOpenAtPolicyPath(directoryFD, linkPath,
        linkPolicyStorage, sizeof(linkPolicyStorage));
    if (linkPolicy == NULL) { errno = EPERM; return -1; }
    return mosaicSecureSymlinkCreate(actualTarget, linkPolicy);
}

__attribute__((used, visibility("default")))
int linkat(int fromFD, const char* from, int toFD, const char* to, int flags) {
    MosaicLinkAtFn native = mosaic_native_linkat();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char fromStorage[PATH_MAX], toStorage[PATH_MAX];
    const char* actualFrom = mosaicAtArgument(from, fromStorage, sizeof(fromStorage));
    const char* actualTo = mosaicAtArgument(to, toStorage, sizeof(toStorage));
    if (actualFrom == NULL || actualTo == NULL) return -1;
    if (mosaicSandboxFastPathDisabled()) return native(fromFD, actualFrom, toFD, actualTo, flags);
    char fromPolicyStorage[PATH_MAX], toPolicyStorage[PATH_MAX];
    const char* fromPolicy = mosaicOpenAtPolicyPath(fromFD, from,
        fromPolicyStorage, sizeof(fromPolicyStorage));
    const char* toPolicy = mosaicOpenAtPolicyPath(toFD, to,
        toPolicyStorage, sizeof(toPolicyStorage));
    if (fromPolicy == NULL || toPolicy == NULL) { errno = EPERM; return -1; }
    return mosaicSecureHardLink(fromPolicy, toPolicy, flags);
}

__attribute__((used, visibility("default")))
ssize_t readlinkat(int directoryFD, const char* path, char* buffer, size_t capacity) {
    MosaicReadlinkAtFn native = mosaic_native_readlinkat();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char storage[PATH_MAX], nativeTarget[PATH_MAX];
    const char* actual = mosaicAtArgument(path, storage, sizeof(storage));
    if (actual == NULL || !mosaicAuthorizeAt(directoryFD, path, "read")) return -1;
    const ssize_t count = native(directoryFD, actual, nativeTarget, sizeof(nativeTarget) - 1);
    if (count < 0) return count;
    nativeTarget[count] = '\0';
    const char* guest = nativeTarget[0] == '/' ? mosaicGuestPathFromNative(nativeTarget) : nativeTarget;
    const size_t length = strlen(guest);
    const size_t copied = length < capacity ? length : capacity;
    if (copied != 0) memcpy(buffer, guest, copied);
    return (ssize_t)copied;
}

__attribute__((used, visibility("default")))
int truncate(const char* path, off_t length) {
    MosaicTruncateFn native = mosaic_native_truncate();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char storage[PATH_MAX];
    const char* actual = mosaicTranslatePath(path, storage, sizeof(storage));
    if (actual == NULL) return -1;
    if (mosaicSandboxFastPathDisabled()) return native(actual, length);

    char policyStorage[PATH_MAX];
    const char* policyPath = path != NULL && path[0] == '/'
        ? actual
        : mosaicOpenAtPolicyPath(AT_FDCWD, path, policyStorage, sizeof(policyStorage));
    if (policyPath == NULL) { errno = EPERM; return -1; }
    int fd = mosaicSecureAuthorizedOpen(policyPath, O_WRONLY, 0, 0);
    if (fd < 0) return -1;
    if (ftruncate(fd, length) != 0) {
        const int savedErrno = errno;
        close(fd);
        errno = savedErrno;
        return -1;
    }
    return close(fd);
}

__attribute__((used, visibility("default")))
int utimes(const char* path, const struct timeval times[2]) {
    MosaicUtimesFn native = mosaic_native_utimes();
    MosaicUtimensAtFn nativeAt = mosaic_native_utimensat();
    if (native == NULL || nativeAt == NULL) { errno = ENOSYS; return -1; }
    char storage[PATH_MAX];
    const char* actual = mosaicTranslatePath(path, storage, sizeof(storage));
    if (actual == NULL) return -1;
    if (mosaicSandboxFastPathDisabled()) return native(actual, times);
    char policyStorage[PATH_MAX];
    const char* policy = path != NULL && path[0] == '/' ? actual
        : mosaicOpenAtPolicyPath(AT_FDCWD, path, policyStorage, sizeof(policyStorage));
    MosaicAnchoredPath anchored;
    if (policy == NULL || !mosaicPrepareAnchoredFollowingMutation(policy, "write", &anchored)) return -1;
    struct timespec converted[2];
    const struct timespec* nativeTimes = NULL;
    if (times != NULL) {
        for (int index = 0; index < 2; ++index) {
            converted[index].tv_sec = times[index].tv_sec;
            converted[index].tv_nsec = times[index].tv_usec * 1000L;
        }
        nativeTimes = converted;
    }
    int result = nativeAt(anchored.parentFD, anchored.leaf, nativeTimes, 0);
    const int savedErrno = errno;
    mosaicAnchoredPathClose(&anchored);
    errno = savedErrno;
    return result;
}

__attribute__((used, visibility("default")))
int lutimes(const char* path, const struct timeval times[2]) {
    MosaicLutimesFn native = mosaic_native_lutimes();
    MosaicUtimensAtFn nativeAt = mosaic_native_utimensat();
    if (native == NULL || nativeAt == NULL) { errno = ENOSYS; return -1; }
    char storage[PATH_MAX];
    const char* actual = mosaicTranslatePath(path, storage, sizeof(storage));
    if (actual == NULL) return -1;
    if (mosaicSandboxFastPathDisabled()) return native(actual, times);
    char policyStorage[PATH_MAX];
    const char* policy = path != NULL && path[0] == '/' ? actual
        : mosaicOpenAtPolicyPath(AT_FDCWD, path, policyStorage, sizeof(policyStorage));
    MosaicAnchoredPath anchored;
    if (policy == NULL || !mosaicPrepareAnchoredMutation(policy, "write", 0, &anchored)) return -1;
    struct timespec converted[2];
    const struct timespec* nativeTimes = NULL;
    if (times != NULL) {
        for (int index = 0; index < 2; ++index) {
            converted[index].tv_sec = times[index].tv_sec;
            converted[index].tv_nsec = times[index].tv_usec * 1000L;
        }
        nativeTimes = converted;
    }
    int flags = 0;
#ifdef AT_SYMLINK_NOFOLLOW
    flags = AT_SYMLINK_NOFOLLOW;
#endif
    int result = nativeAt(anchored.parentFD, anchored.leaf, nativeTimes, flags);
    const int savedErrno = errno;
    mosaicAnchoredPathClose(&anchored);
    errno = savedErrno;
    return result;
}

__attribute__((used, visibility("default")))
long pathconf(const char* path, int name) {
    MosaicPathconfFn native = mosaic_native_pathconf();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char storage[PATH_MAX];
    const char* actual = mosaicTranslatePath(path, storage, sizeof(storage));
    if (actual == NULL || !mosaicSandboxAuthorizeFilesystem("metadata", actual)) return -1;
    return native(actual, name);
}

__attribute__((used, visibility("default")))
int statfs(const char* path, struct statfs* status) {
    MosaicStatfsFn native = mosaic_native_statfs();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char storage[PATH_MAX];
    const char* actual = mosaicTranslatePath(path, storage, sizeof(storage));
    if (actual == NULL || !mosaicSandboxAuthorizeFilesystem("metadata", actual)) return -1;
    return native(actual, status);
}

static int mosaicSecureGetattrlist(const char* policyPath, void* attrList,
                                   void* attrBuf, size_t attrBufSize,
                                   unsigned long options) {
    MosaicFgetattrlistFn nativeFD = mosaic_native_fgetattrlist();
    if (nativeFD == NULL) { errno = ENOSYS; return -1; }
    MosaicAnchoredPath anchored;
    int prepared = 0;
    if ((options & FSOPT_NOFOLLOW) != 0)
        prepared = mosaicPrepareAnchoredMutation(policyPath, "metadata", 0, &anchored);
    else
        prepared = mosaicPrepareAnchoredFollowingMutation(policyPath, "metadata", &anchored);
    if (!prepared) return -1;
    int fd = mosaicOpenAnchoredObject(&anchored);
    mosaicAnchoredPathClose(&anchored);
    if (fd < 0) return -1;
    const int result = nativeFD(fd, attrList, attrBuf, attrBufSize, options);
    const int savedErrno = result != 0 ? errno : 0;
    close(fd);
    if (result != 0) errno = savedErrno;
    return result;
}

__attribute__((used, visibility("default")))
int getattrlist(const char* path, void* attrList, void* attrBuf, size_t attrBufSize, unsigned int options) {
    MosaicGetattrlistFn native = mosaic_native_getattrlist();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char storage[PATH_MAX];
    const char* actual = mosaicTranslatePath(path, storage, sizeof(storage));
    if (actual == NULL) return -1;
    if (mosaicSandboxFastPathDisabled()) return native(actual, attrList, attrBuf, attrBufSize, options);
    return mosaicSecureGetattrlist(actual, attrList, attrBuf, attrBufSize, options);
}

__attribute__((used, visibility("default")))
int getattrlistat(int directoryFD, const char* path, void* attrList, void* attrBuf,
                  size_t attrBufSize, unsigned long options) {
    MosaicGetattrlistAtFn native = mosaic_native_getattrlistat();
    if (native == NULL) { errno = ENOSYS; return -1; }
    char storage[PATH_MAX];
    const char* actual = mosaicAtArgument(path, storage, sizeof(storage));
    if (actual == NULL) return -1;
    if (mosaicSandboxFastPathDisabled())
        return native(directoryFD, actual, attrList, attrBuf, attrBufSize, options);
    char policyStorage[PATH_MAX];
    const char* policy = mosaicOpenAtPolicyPath(directoryFD, path, policyStorage, sizeof(policyStorage));
    if (policy == NULL) { errno = EPERM; return -1; }
    return mosaicSecureGetattrlist(policy, attrList, attrBuf, attrBufSize, options);
}

__attribute__((used, visibility("default")))
int setattrlist(const char* path, void* attrList, void* attrBuf, size_t attrBufSize, unsigned int options) {
    MosaicSetattrlistFn native = mosaic_native_setattrlist();
    MosaicFsetattrlistFn nativeFD = mosaic_native_fsetattrlist();
    if (native == NULL || nativeFD == NULL) { errno = ENOSYS; return -1; }
    char storage[PATH_MAX];
    const char* actual = mosaicTranslatePath(path, storage, sizeof(storage));
    if (actual == NULL) return -1;
    if (mosaicSandboxFastPathDisabled()) return native(actual, attrList, attrBuf, attrBufSize, options);

    MosaicAnchoredPath anchored;
    int prepared = 0;
    if ((options & FSOPT_NOFOLLOW) != 0)
        prepared = mosaicPrepareAnchoredMutation(actual, "write", 0, &anchored);
    else
        prepared = mosaicPrepareAnchoredFollowingMutation(actual, "write", &anchored);
    if (!prepared) return -1;
    int fd = mosaicOpenAnchoredObject(&anchored);
    mosaicAnchoredPathClose(&anchored);
    if (fd < 0) return -1;
    const int result = nativeFD(fd, attrList, attrBuf, attrBufSize, options);
    const int savedErrno = result != 0 ? errno : 0;
    close(fd);
    if (result != 0) errno = savedErrno;
    return result;
}
