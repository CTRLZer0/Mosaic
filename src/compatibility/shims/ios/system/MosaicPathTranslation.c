// Mosaic — guest/native path translation helpers.
// SPDX-License-Identifier: AGPL-3.0-only

#include "MosaicPathTranslation.h"

#include <errno.h>
#include <limits.h>
#include <stddef.h>
#include <string.h>

#include "MosaicSandboxFastPath.h"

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

int mosaicNormalizeGuestAbsolute(const char* path,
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

const char* mosaicTranslatePath(const char* path,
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

const char* mosaicGuestPathFromNative(const char* nativePath) {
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
