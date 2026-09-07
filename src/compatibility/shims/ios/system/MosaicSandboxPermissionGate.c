/*
 * Mosaic — cooperative sandbox permission gate implementation.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include "MosaicSandboxPermissionGate.h"
#include "MosaicSandboxFastPath.h"
#include "MosaicSandboxRuntimeConfig.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

typedef int (*MosaicGateOpenFn)(const char*, int, ...);
typedef int (*MosaicGateCloseFn)(int);
typedef ssize_t (*MosaicGateReadFn)(int, void*, size_t);
typedef ssize_t (*MosaicGateWriteFn)(int, const void*, size_t);
typedef int (*MosaicGateRenameFn)(const char*, const char*);
typedef int (*MosaicGateUnlinkFn)(const char*);
typedef int (*MosaicGateLstatFn)(const char*, struct stat*);
typedef int (*MosaicGateStatFn)(const char*, struct stat*);
typedef char* (*MosaicGateRealpathFn)(const char*, char*);

typedef struct {
    int kind; // 1 = existing object, 2 = non-existing leaf anchored to parent
    dev_t pathDevice;
    ino_t pathInode;
    dev_t resolvedDevice;
    ino_t resolvedInode;
    mode_t resolvedMode;
    char canonical[PATH_MAX];
} MosaicGateFingerprint;

static MosaicGateOpenFn mosaicGateOpen(void) {
    static MosaicGateOpenFn fn;
    if (fn == NULL) fn = (MosaicGateOpenFn)dlsym(RTLD_NEXT, "open");
    return fn;
}
static MosaicGateCloseFn mosaicGateClose(void) {
    static MosaicGateCloseFn fn;
    if (fn == NULL) fn = (MosaicGateCloseFn)dlsym(RTLD_NEXT, "close");
    return fn;
}
static MosaicGateReadFn mosaicGateRead(void) {
    static MosaicGateReadFn fn;
    if (fn == NULL) fn = (MosaicGateReadFn)dlsym(RTLD_NEXT, "read");
    return fn;
}
static MosaicGateWriteFn mosaicGateWrite(void) {
    static MosaicGateWriteFn fn;
    if (fn == NULL) fn = (MosaicGateWriteFn)dlsym(RTLD_NEXT, "write");
    return fn;
}
static MosaicGateRenameFn mosaicGateRename(void) {
    static MosaicGateRenameFn fn;
    if (fn == NULL) fn = (MosaicGateRenameFn)dlsym(RTLD_NEXT, "rename");
    return fn;
}
static MosaicGateUnlinkFn mosaicGateUnlink(void) {
    static MosaicGateUnlinkFn fn;
    if (fn == NULL) fn = (MosaicGateUnlinkFn)dlsym(RTLD_NEXT, "unlink");
    return fn;
}
static MosaicGateLstatFn mosaicGateLstat(void) {
    static MosaicGateLstatFn fn;
    if (fn == NULL) fn = (MosaicGateLstatFn)dlsym(RTLD_NEXT, "lstat");
    return fn;
}
static MosaicGateStatFn mosaicGateStat(void) {
    static MosaicGateStatFn fn;
    if (fn == NULL) fn = (MosaicGateStatFn)dlsym(RTLD_NEXT, "stat");
    return fn;
}
static MosaicGateRealpathFn mosaicGateRealpath(void) {
    static MosaicGateRealpathFn fn;
    if (fn == NULL) fn = (MosaicGateRealpathFn)dlsym(RTLD_NEXT, "realpath");
    return fn;
}

static int mosaicGateWriteAll(int fd, const void* bytes, size_t length) {
    MosaicGateWriteFn writeFn = mosaicGateWrite();
    if (writeFn == NULL) return 0;
    const unsigned char* cursor = (const unsigned char*)bytes;
    while (length != 0) {
        ssize_t count = writeFn(fd, cursor, length);
        if (count > 0) {
            cursor += (size_t)count;
            length -= (size_t)count;
            continue;
        }
        if (count < 0 && errno == EINTR) continue;
        return 0;
    }
    return 1;
}

static int mosaicGateHexEncode(const char* input, char* output, size_t capacity) {
    static const char digits[] = "0123456789abcdef";
    if (input == NULL || output == NULL) return 0;
    const size_t length = strlen(input);
    if (length > (capacity - 1) / 2) return 0;
    for (size_t index = 0; index < length; ++index) {
        const unsigned char value = (unsigned char)input[index];
        output[index * 2] = digits[value >> 4];
        output[index * 2 + 1] = digits[value & 0xf];
    }
    output[length * 2] = '\0';
    return 1;
}

static int mosaicGateAnchoredCanonicalPath(const char* path, char* output, size_t capacity) {
    MosaicGateRealpathFn realpathFn = mosaicGateRealpath();
    if (path == NULL || output == NULL || capacity == 0 || realpathFn == NULL) return 0;
    if (realpathFn(path, output) != NULL) return 1;

    char parent[PATH_MAX];
    const size_t length = strnlen(path, sizeof(parent));
    if (length == 0 || length >= sizeof(parent)) return 0;
    memcpy(parent, path, length + 1);
    size_t parentLength = strlen(parent);
    while (parentLength > 1 && parent[parentLength - 1] == '/') {
        parent[--parentLength] = '\0';
    }
    char* slash = strrchr(parent, '/');
    if (slash == NULL || slash[1] == '\0') return 0;
    char leaf[PATH_MAX];
    if (snprintf(leaf, sizeof(leaf), "%s", slash + 1) <= 0) return 0;
    if (slash == parent) slash[1] = '\0'; else *slash = '\0';
    char canonicalParent[PATH_MAX];
    if (realpathFn(parent, canonicalParent) == NULL) return 0;
    const int count = snprintf(output, capacity, "%s%s%s", canonicalParent,
        strcmp(canonicalParent, "/") == 0 ? "" : "/", leaf);
    return count > 0 && (size_t)count < capacity;
}

static int mosaicGateFingerprint(const char* path, MosaicGateFingerprint* fingerprint) {
    MosaicGateLstatFn lstatFn = mosaicGateLstat();
    MosaicGateStatFn statFn = mosaicGateStat();
    MosaicGateRealpathFn realpathFn = mosaicGateRealpath();
    if (path == NULL || fingerprint == NULL || lstatFn == NULL ||
        statFn == NULL || realpathFn == NULL) return 0;
    memset(fingerprint, 0, sizeof(*fingerprint));

    struct stat lexicalStatus;
    if (lstatFn(path, &lexicalStatus) == 0) {
        fingerprint->kind = 1;
        fingerprint->pathDevice = lexicalStatus.st_dev;
        fingerprint->pathInode = lexicalStatus.st_ino;
        if (realpathFn(path, fingerprint->canonical) == NULL) return 0;
        struct stat resolvedStatus;
        if (statFn(fingerprint->canonical, &resolvedStatus) != 0) return 0;
        fingerprint->resolvedDevice = resolvedStatus.st_dev;
        fingerprint->resolvedInode = resolvedStatus.st_ino;
        fingerprint->resolvedMode = resolvedStatus.st_mode;
        return 1;
    }
    if (errno != ENOENT) return 0;

    char parent[PATH_MAX];
    const size_t length = strnlen(path, sizeof(parent));
    if (length == 0 || length >= sizeof(parent)) return 0;
    memcpy(parent, path, length + 1);
    char* slash = strrchr(parent, '/');
    if (slash == NULL || slash[1] == '\0') return 0;
    if (slash == parent) slash[1] = '\0'; else *slash = '\0';
    if (lstatFn(parent, &lexicalStatus) != 0) return 0;
    fingerprint->kind = 2;
    fingerprint->pathDevice = lexicalStatus.st_dev;
    fingerprint->pathInode = lexicalStatus.st_ino;

    char canonicalParent[PATH_MAX];
    if (realpathFn(parent, canonicalParent) == NULL) return 0;
    struct stat resolvedParent;
    if (statFn(canonicalParent, &resolvedParent) != 0) return 0;
    fingerprint->resolvedDevice = resolvedParent.st_dev;
    fingerprint->resolvedInode = resolvedParent.st_ino;
    fingerprint->resolvedMode = resolvedParent.st_mode;
    return mosaicGateAnchoredCanonicalPath(path, fingerprint->canonical,
                                           sizeof(fingerprint->canonical));
}

static int mosaicGateFingerprintMatches(const MosaicGateFingerprint* before,
                                        const char* path) {
    MosaicGateFingerprint after;
    if (before == NULL || !mosaicGateFingerprint(path, &after)) return 0;
    return before->kind == after.kind &&
           before->pathDevice == after.pathDevice && before->pathInode == after.pathInode &&
           before->resolvedDevice == after.resolvedDevice &&
           before->resolvedInode == after.resolvedInode &&
           strcmp(before->canonical, after.canonical) == 0;
}

static const char* mosaicGateLogicalAlias(const char* nativeResource,
                                          const char* guestKey,
                                          const char* nativeKey,
                                          char* storage, size_t capacity) {
    const char* guest = mosaicSandboxConfigValue(guestKey);
    const char* native = mosaicSandboxConfigValue(nativeKey);
    if (nativeResource == NULL || guest == NULL || native == NULL ||
        guest[0] != '/' || native[0] != '/') return NULL;
    const size_t nativeLength = strlen(native);
    if (strncmp(nativeResource, native, nativeLength) != 0 ||
        (nativeResource[nativeLength] != '\0' && nativeResource[nativeLength] != '/')) return NULL;
    const char* suffix = nativeResource + nativeLength;
    const size_t guestLength = strlen(guest);
    const size_t suffixLength = strlen(suffix);
    if (guestLength + suffixLength + 1 > capacity) return NULL;
    memcpy(storage, guest, guestLength);
    memcpy(storage + guestLength, suffix, suffixLength + 1);
    return storage;
}

static const char* mosaicGateLogicalResource(const char* nativeResource,
                                             char* storage, size_t capacity) {
    if (nativeResource == NULL || storage == NULL || capacity < 2) return nativeResource;
    const char* alias = mosaicGateLogicalAlias(nativeResource, "MOSAIC_GUEST_CACHE",
        "MOSAIC_GUEST_CACHE_NATIVE", storage, capacity);
    if (alias == NULL) alias = mosaicGateLogicalAlias(nativeResource, "MOSAIC_GUEST_HOME",
        "MOSAIC_GUEST_HOME_NATIVE", storage, capacity);
    if (alias == NULL) alias = mosaicGateLogicalAlias(nativeResource, "MOSAIC_GUEST_TMPDIR",
        "MOSAIC_SANDBOX_TEMP_ROOT", storage, capacity);
    if (alias != NULL) return alias;
    const char* vfsRoot = mosaicSandboxConfigValue("MOSAIC_CLI_ROOT");
    if (vfsRoot == NULL || vfsRoot[0] != '/') return nativeResource;
    const size_t rootLength = strlen(vfsRoot);
    if (strncmp(nativeResource, vfsRoot, rootLength) != 0 ||
        (nativeResource[rootLength] != '\0' && nativeResource[rootLength] != '/')) {
        return nativeResource;
    }
    const char* suffix = nativeResource + rootLength;
    if (*suffix == '\0') suffix = "/";
    const size_t length = strlen(suffix);
    if (length + 1 > capacity) return nativeResource;
    memcpy(storage, suffix, length + 1);
    return storage;
}

static _Atomic uint64_t mosaicGateSequence = 1;

static void mosaicGateRequestID(char* output, size_t capacity) {
    uint64_t threadID = 0;
#if defined(__APPLE__)
    (void)pthread_threadid_np(NULL, &threadID);
#else
    threadID = (uint64_t)(uintptr_t)pthread_self();
#endif
    const uint64_t sequence = atomic_fetch_add(&mosaicGateSequence, 1);
    snprintf(output, capacity, "%ld-%llu-%llu", (long)getpid(),
             (unsigned long long)threadID, (unsigned long long)sequence);
}

static int mosaicGateBuildPaths(const char* directory, const char* requestID,
                                char* requestPath, char* responsePath,
                                char* temporaryPath, size_t capacity) {
    if (directory == NULL || directory[0] != '/' || requestID == NULL) return 0;
    const int a = snprintf(requestPath, capacity, "%s/permission.%s.request",
                           directory, requestID);
    const int b = snprintf(responsePath, capacity, "%s/permission.%s.response",
                           directory, requestID);
    const int c = snprintf(temporaryPath, capacity, "%s/.permission.%s.tmp",
                           directory, requestID);
    return a > 0 && b > 0 && c > 0 &&
           (size_t)a < capacity && (size_t)b < capacity && (size_t)c < capacity;
}

static int mosaicGatePublishRequest(const char* requestPath, const char* temporaryPath,
                                    const char* requestID, const char* operation,
                                    const char* resource) {
    MosaicGateOpenFn openFn = mosaicGateOpen();
    MosaicGateCloseFn closeFn = mosaicGateClose();
    MosaicGateRenameFn renameFn = mosaicGateRename();
    MosaicGateUnlinkFn unlinkFn = mosaicGateUnlink();
    if (openFn == NULL || closeFn == NULL || renameFn == NULL || unlinkFn == NULL) return 0;

    const char* transportID = mosaicSandboxConfigValue("MOSAIC_SANDBOX_TRANSPORT_ID");
    const char* runnerSlot = mosaicSandboxConfigValue("MOSAIC_RUNNER_SLOT");
    const char* runnerGeneration = mosaicSandboxConfigValue("MOSAIC_RUNNER_GENERATION");
    if (transportID == NULL || transportID[0] == '\0' ||
        runnerSlot == NULL || runnerSlot[0] == '\0' ||
        runnerGeneration == NULL || runnerGeneration[0] == '\0') return 0;

    char resourceHex[PATH_MAX * 2 + 1];
    if (!mosaicGateHexEncode(resource, resourceHex, sizeof(resourceHex))) return 0;
    const int mainThread =
#if defined(__APPLE__)
        pthread_main_np() != 0;
#else
        0;
#endif
    char body[PATH_MAX * 2 + 768];
    const int length = snprintf(body, sizeof(body),
        "version=1\nrequest_id=%s\ntransport_id=%s\nrunner_slot=%s\nrunner_generation=%s\n"
        "operation=%s\nresource_hex=%s\npid=%ld\nmain_thread=%d\n",
        requestID, transportID, runnerSlot, runnerGeneration,
        operation, resourceHex, (long)getpid(), mainThread);
    if (length <= 0 || (size_t)length >= sizeof(body)) return 0;

    (void)unlinkFn(temporaryPath);
    int fd = openFn(temporaryPath, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) return 0;
    const int wrote = mosaicGateWriteAll(fd, body, (size_t)length);
    const int closed = closeFn(fd) == 0;
    if (!wrote || !closed || renameFn(temporaryPath, requestPath) != 0) {
        (void)unlinkFn(temporaryPath);
        return 0;
    }
    return 1;
}

static int mosaicGateResponseField(const char* body, const char* key,
                                   char* output, size_t capacity) {
    if (body == NULL || key == NULL || output == NULL || capacity == 0) return 0;
    const size_t keyLength = strlen(key);
    int matches = 0;
    const char* cursor = body;
    while (*cursor != '\0') {
        const char* end = strchr(cursor, '\n');
        if (end == NULL) end = cursor + strlen(cursor);
        const char* equals = memchr(cursor, '=', (size_t)(end - cursor));
        if (equals != NULL && (size_t)(equals - cursor) == keyLength &&
            memcmp(cursor, key, keyLength) == 0) {
            if (++matches != 1) return 0;
            const char* value = equals + 1;
            size_t length = (size_t)(end - value);
            if (length > 0 && value[length - 1] == '\r') --length;
            if (length + 1 > capacity) return 0;
            memcpy(output, value, length);
            output[length] = '\0';
        }
        if (*end == '\0') break;
        cursor = end + 1;
    }
    return matches == 1;
}

static int mosaicGateReadDecision(const char* responsePath, const char* requestID,
                                  int* allowedOut) {
    MosaicGateOpenFn openFn = mosaicGateOpen();
    MosaicGateCloseFn closeFn = mosaicGateClose();
    MosaicGateReadFn readFn = mosaicGateRead();
    if (openFn == NULL || closeFn == NULL || readFn == NULL || allowedOut == NULL) return 0;
    int flags = O_RDONLY | O_CLOEXEC;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    int fd = openFn(responsePath, flags);
    if (fd < 0) return 0;
    struct stat status;
    if (fstat(fd, &status) != 0 || !S_ISREG(status.st_mode) ||
        status.st_size <= 0 || status.st_size >= 2048) {
        (void)closeFn(fd);
        return 0;
    }
    char body[2048];
    size_t used = 0;
    while (used < (size_t)status.st_size) {
        ssize_t count = readFn(fd, body + used, (size_t)status.st_size - used);
        if (count > 0) { used += (size_t)count; continue; }
        if (count < 0 && errno == EINTR) continue;
        (void)closeFn(fd);
        return 0;
    }
    (void)closeFn(fd);
    body[used] = '\0';

    const char* transportID = mosaicSandboxConfigValue("MOSAIC_SANDBOX_TRANSPORT_ID");
    const char* runnerSlot = mosaicSandboxConfigValue("MOSAIC_RUNNER_SLOT");
    const char* runnerGeneration = mosaicSandboxConfigValue("MOSAIC_RUNNER_GENERATION");
    if (transportID == NULL || runnerSlot == NULL || runnerGeneration == NULL) return 0;

    char version[16], bodyRequestID[160], bodyTransport[160];
    char bodySlot[32], bodyGeneration[32], decision[16];
    if (!mosaicGateResponseField(body, "version", version, sizeof(version)) ||
        !mosaicGateResponseField(body, "request_id", bodyRequestID, sizeof(bodyRequestID)) ||
        !mosaicGateResponseField(body, "transport_id", bodyTransport, sizeof(bodyTransport)) ||
        !mosaicGateResponseField(body, "runner_slot", bodySlot, sizeof(bodySlot)) ||
        !mosaicGateResponseField(body, "runner_generation", bodyGeneration, sizeof(bodyGeneration)) ||
        !mosaicGateResponseField(body, "decision", decision, sizeof(decision))) return 0;
    if (strcmp(version, "1") != 0 || strcmp(bodyRequestID, requestID) != 0 ||
        strcmp(bodyTransport, transportID) != 0 || strcmp(bodySlot, runnerSlot) != 0 ||
        strcmp(bodyGeneration, runnerGeneration) != 0) return 0;
    if (strcmp(decision, "allow") == 0) { *allowedOut = 1; return 1; }
    if (strcmp(decision, "deny") == 0) { *allowedOut = 0; return 1; }
    return 0;
}

int mosaicSandboxPermissionGate(const char* operation, const char* resource) {
    if (mosaicSandboxFastPathDisabled()) return 1;
    if (mosaicSandboxFastPathAuditOnly()) return 1;
    if (operation == NULL || resource == NULL || resource[0] != '/') {
        errno = EPERM;
        return 0;
    }

    const char* action = mosaicSandboxConfigValue("MOSAIC_SANDBOX_VIOLATION_ACTION");
    if (action != NULL && strcmp(action, "allow-audit") == 0) return 1;
    if (action != NULL && strcmp(action, "deny") == 0) {
        errno = EPERM;
        return 0;
    }
    const char* directory = mosaicSandboxConfigValue("MOSAIC_SANDBOX_PERMISSION_DIRECTORY");
    if (directory == NULL || directory[0] != '/') {
        errno = EPERM;
        return 0;
    }

    MosaicGateFingerprint fingerprint;
    if (!mosaicGateFingerprint(resource, &fingerprint)) {
        errno = EPERM;
        return 0;
    }

    char logicalResourceStorage[PATH_MAX];
    const char* logicalResource = mosaicGateLogicalResource(
        resource, logicalResourceStorage, sizeof(logicalResourceStorage));
    char requestID[128];
    char requestPath[PATH_MAX], responsePath[PATH_MAX], temporaryPath[PATH_MAX];
    mosaicGateRequestID(requestID, sizeof(requestID));
    if (!mosaicGateBuildPaths(directory, requestID, requestPath, responsePath,
                              temporaryPath, sizeof(requestPath)) ||
        !mosaicGatePublishRequest(requestPath, temporaryPath, requestID, operation, logicalResource)) {
        errno = EIO;
        return 0;
    }

    const struct timespec sleepInterval = { .tv_sec = 0, .tv_nsec = 25 * 1000 * 1000 };
    const time_t deadline = time(NULL) + 10 * 60;
    int allowed = 0;
    for (;;) {
        if (mosaicGateReadDecision(responsePath, requestID, &allowed)) break;
        if (time(NULL) >= deadline) {
            MosaicGateUnlinkFn unlinkFn = mosaicGateUnlink();
            if (unlinkFn != NULL) (void)unlinkFn(requestPath);
            errno = ETIMEDOUT;
            return 0;
        }
        (void)nanosleep(&sleepInterval, NULL);
    }

    MosaicGateUnlinkFn unlinkFn = mosaicGateUnlink();
    if (unlinkFn != NULL) {
        (void)unlinkFn(requestPath);
        (void)unlinkFn(responsePath);
    }
    if (!allowed) {
        errno = EPERM;
        return 0;
    }

    // The host's decision is a one-shot capability for this exact request.
    // Revalidate the object (or creation parent) after the user interaction so
    // a symlink/file swap while the thread was parked cannot inherit the grant.
    if (!mosaicGateFingerprintMatches(&fingerprint, resource)) {
        errno = ESTALE;
        return 0;
    }
    return 1;
}
