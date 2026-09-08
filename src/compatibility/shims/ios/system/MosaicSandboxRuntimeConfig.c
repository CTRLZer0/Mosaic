/*
 * Mosaic — immutable runtime sandbox configuration.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include "MosaicSandboxRuntimeConfig.h"

#include <pthread.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#define MOSAIC_SANDBOX_CONFIG_MAX_VALUE (32u * 1024u)

typedef struct {
    const char* key;
    char* value;
} MosaicSandboxConfigEntry;

static MosaicSandboxConfigEntry gEntries[] = {
    {"MOSAIC_SANDBOX_ENABLED", NULL},
    {"MOSAIC_SANDBOX_MODE", NULL},
    {"MOSAIC_SANDBOX_VIOLATION_ACTION", NULL},
    {"MOSAIC_SANDBOX_PERMISSION_DIRECTORY", NULL},
    {"MOSAIC_SANDBOX_TRANSPORT_ID", NULL},
    {"MOSAIC_RUNNER_SLOT", NULL},
    {"MOSAIC_RUNNER_GENERATION", NULL},
    {"MOSAIC_RUNNER_RESPONSE_PATH", NULL},
    {"MOSAIC_RUNNER_APP_GROUP_PATH", NULL},
    {"MOSAIC_NETWORK_ACCESS", NULL},

    {"MOSAIC_GUEST_BUNDLE_PATH", NULL},
    {"MOSAIC_GUEST_EXECUTABLE_PATH", NULL},
    {"MOSAIC_GUEST_ROOT", NULL},
    {"MOSAIC_CLI_ROOT", NULL},
    {"MOSAIC_GUEST_STANDARD_VFS", NULL},
    {"MOSAIC_GUEST_HOME", NULL},
    {"MOSAIC_GUEST_HOME_NATIVE", NULL},
    {"MOSAIC_GUEST_CACHE", NULL},
    {"MOSAIC_GUEST_CACHE_NATIVE", NULL},
    {"MOSAIC_GUEST_TMPDIR", NULL},
    {"MOSAIC_RUNNER_FRAMEWORKS_PATH", NULL},
    {"MOSAIC_SANDBOX_RUNTIME_ROOT", NULL},
    {"MOSAIC_SANDBOX_DATA_ROOT", NULL},
    {"MOSAIC_SANDBOX_CACHE_ROOT", NULL},
    {"MOSAIC_SANDBOX_TEMP_ROOT", NULL},
    {"MOSAIC_SANDBOX_APPDATA_ROOT", NULL},
    {"MOSAIC_SANDBOX_OWN_APPDATA_ROOT", NULL},
    {"MOSAIC_SANDBOX_USER_READ_ROOTS", NULL},
    {"MOSAIC_SANDBOX_USER_WRITE_ROOTS", NULL},
    {"MOSAIC_SANDBOX_CAPABILITIES_V1", NULL},
    {"MOSAIC_SANDBOX_EXTRA_READ_ROOTS", NULL},
    {"MOSAIC_SANDBOX_EXTRA_WRITE_ROOTS", NULL},
    {"MOSAIC_SANDBOX_EXTRA_EXEC_ROOTS", NULL},
    {"MOSAIC_SANDBOX_ALLOW_RPATH_DLOPEN", NULL},
    {"MOSAIC_OPENGL_SHIM_PATH", NULL},
};

static pthread_mutex_t gConfigLock = PTHREAD_MUTEX_INITIALIZER;
static _Atomic int gFrozen;
// Unlike the entries above, this is process identity rather than authority.
// It is allowed to change after an in-process execve handoff, but only through
// the narrow setter below. Keeping it in a fixed buffer avoids dangling
// pointers while callers copy the value under the same lock.
static char gCurrentGuestExecutablePath[PATH_MAX];

static size_t mosaicSandboxEntryCount(void) {
    return sizeof(gEntries) / sizeof(gEntries[0]);
}

static MosaicSandboxConfigEntry* mosaicFindEntry(const char* key) {
    if (key == NULL || key[0] == '\0') return NULL;
    for (size_t index = 0; index < mosaicSandboxEntryCount(); ++index) {
        if (strcmp(gEntries[index].key, key) == 0) return &gEntries[index];
    }
    return NULL;
}

static void mosaicDiscardCopies(void) {
    for (size_t index = 0; index < mosaicSandboxEntryCount(); ++index) {
        free(gEntries[index].value);
        gEntries[index].value = NULL;
    }
}

int mosaicSandboxFreezeEnvironment(void) {
    if (atomic_load_explicit(&gFrozen, memory_order_acquire)) return 1;
    if (pthread_mutex_lock(&gConfigLock) != 0) return 0;
    if (atomic_load_explicit(&gFrozen, memory_order_relaxed)) {
        pthread_mutex_unlock(&gConfigLock);
        return 1;
    }

    mosaicDiscardCopies();
    for (size_t index = 0; index < mosaicSandboxEntryCount(); ++index) {
        const char* value = getenv(gEntries[index].key);
        if (value == NULL) continue;
        const size_t length = strnlen(value, MOSAIC_SANDBOX_CONFIG_MAX_VALUE + 1u);
        if (length > MOSAIC_SANDBOX_CONFIG_MAX_VALUE) {
            mosaicDiscardCopies();
            pthread_mutex_unlock(&gConfigLock);
            return 0;
        }
        char* copy = malloc(length + 1u);
        if (copy == NULL) {
            mosaicDiscardCopies();
            pthread_mutex_unlock(&gConfigLock);
            return 0;
        }
        memcpy(copy, value, length + 1u);
        gEntries[index].value = copy;
    }

    MosaicSandboxConfigEntry* executableEntry =
        mosaicFindEntry("MOSAIC_GUEST_EXECUTABLE_PATH");
    gCurrentGuestExecutablePath[0] = '\0';
    if (executableEntry != NULL && executableEntry->value != NULL) {
        const size_t executableLength = strlen(executableEntry->value);
        if (executableLength >= sizeof(gCurrentGuestExecutablePath)) {
            mosaicDiscardCopies();
            pthread_mutex_unlock(&gConfigLock);
            return 0;
        }
        memcpy(gCurrentGuestExecutablePath, executableEntry->value, executableLength + 1u);
    }

    atomic_store_explicit(&gFrozen, 1, memory_order_release);
    pthread_mutex_unlock(&gConfigLock);
    return 1;
}

const char* mosaicSandboxConfigValue(const char* key) {
    MosaicSandboxConfigEntry* entry = mosaicFindEntry(key);
    if (entry == NULL) return NULL;
    if (!atomic_load_explicit(&gFrozen, memory_order_acquire)) return getenv(key);
    return entry->value;
}

int mosaicSandboxEnvironmentFrozen(void) {
    return atomic_load_explicit(&gFrozen, memory_order_acquire) != 0;
}

int mosaicRuntimeSetGuestExecutablePath(const char* path) {
    if (path == NULL || path[0] != '/') return 0;
    const size_t length = strnlen(path, sizeof(gCurrentGuestExecutablePath));
    if (length == 0 || length >= sizeof(gCurrentGuestExecutablePath)) return 0;
    if (pthread_mutex_lock(&gConfigLock) != 0) return 0;
    memcpy(gCurrentGuestExecutablePath, path, length + 1u);
    pthread_mutex_unlock(&gConfigLock);
    return 1;
}

int mosaicRuntimeCopyGuestExecutablePath(char* buffer, size_t bufferSize) {
    if (buffer == NULL || bufferSize == 0) return 0;
    if (pthread_mutex_lock(&gConfigLock) != 0) return 0;
    const char* source = gCurrentGuestExecutablePath;
    if (source[0] == '\0') {
        MosaicSandboxConfigEntry* entry =
            mosaicFindEntry("MOSAIC_GUEST_EXECUTABLE_PATH");
        if (entry != NULL && entry->value != NULL) source = entry->value;
        else if (!atomic_load_explicit(&gFrozen, memory_order_relaxed)) {
            const char* environment = getenv("MOSAIC_GUEST_EXECUTABLE_PATH");
            if (environment != NULL) source = environment;
        }
    }
    const size_t length = source != NULL ? strlen(source) : 0;
    if (length == 0 || length >= bufferSize) {
        pthread_mutex_unlock(&gConfigLock);
        return 0;
    }
    memcpy(buffer, source, length + 1u);
    pthread_mutex_unlock(&gConfigLock);
    return 1;
}
