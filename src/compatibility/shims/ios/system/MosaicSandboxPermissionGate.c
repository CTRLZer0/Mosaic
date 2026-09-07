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
typedef char* (*MosaicGateRealpathFn)(const char*, char*);

typedef struct {
    int kind; // 1 = existing object, 2 = non-existing leaf anchored to parent
    dev_t device;
    ino_t inode;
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
    if (path == NULL || fingerprint == NULL || lstatFn == NULL) return 0;
    memset(fingerprint, 0, sizeof(*fingerprint));
    struct stat status;
    if (lstatFn(path, &status) == 0) {
        fingerprint->kind = 1;
        fingerprint->device = status.st_dev;
        fingerprint->inode = status.st_ino;
        return mosaicGateAnchoredCanonicalPath(path, fingerprint->canonical,
                                               sizeof(fingerprint->canonical));
    }
    if (errno != ENOENT) return 0;

    char parent[PATH_MAX];
    const size_t length = strnlen(path, sizeof(parent));
    if (length == 0 || length >= sizeof(parent)) return 0;
    memcpy(parent, path, length + 1);
    char* slash = strrchr(parent, '/');
    if (slash == NULL || slash[1] == '\0') return 0;
    if (slash == parent) slash[1] = '\0'; else *slash = '\0';
    if (lstatFn(parent, &status) != 0) return 0;
    fingerprint->kind = 2;
    fingerprint->device = status.st_dev;
    fingerprint->inode = status.st_ino;
    return mosaicGateAnchoredCanonicalPath(path, fingerprint->canonical,
                                           sizeof(fingerprint->canonical));
}

static int mosaicGateFingerprintMatches(const MosaicGateFingerprint* before,
                                        const char* path) {
    MosaicGateFingerprint after;
    if (before == NULL || !mosaicGateFingerprint(path, &after)) return 0;
    return before->kind == after.kind && before->device == after.device &&
           before->inode == after.inode && strcmp(before->canonical, after.canonical) == 0;
}

static const char* mosaicGateLogicalResource(const char* nativeResource,
                                             char* storage, size_t capacity) {
    if (nativeResource == NULL || storage == NULL || capacity < 2) return nativeResource;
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

static int mosaicGateReadDecision(const char* responsePath, const char* requestID,
                                  int* allowedOut) {
    MosaicGateOpenFn openFn = mosaicGateOpen();
    MosaicGateCloseFn closeFn = mosaicGateClose();
    MosaicGateReadFn readFn = mosaicGateRead();
    if (openFn == NULL || closeFn == NULL || readFn == NULL || allowedOut == NULL) return 0;
    int fd = openFn(responsePath, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    char body[2048];
    ssize_t count;
    do { count = readFn(fd, body, sizeof(body) - 1); } while (count < 0 && errno == EINTR);
    (void)closeFn(fd);
    if (count <= 0) return 0;
    body[count] = '\0';

    const char* transportID = mosaicSandboxConfigValue("MOSAIC_SANDBOX_TRANSPORT_ID");
    const char* runnerSlot = mosaicSandboxConfigValue("MOSAIC_RUNNER_SLOT");
    const char* runnerGeneration = mosaicSandboxConfigValue("MOSAIC_RUNNER_GENERATION");
    if (transportID == NULL || runnerSlot == NULL || runnerGeneration == NULL) return 0;
    char expected[512];
    const int expectedLength = snprintf(expected, sizeof(expected),
        "request_id=%s\ntransport_id=%s\nrunner_slot=%s\nrunner_generation=%s\n",
        requestID, transportID, runnerSlot, runnerGeneration);
    if (expectedLength <= 0 || (size_t)expectedLength >= sizeof(expected) ||
        strstr(body, expected) == NULL) return 0;
    if (strstr(body, "decision=allow\n") != NULL) {
        *allowedOut = 1;
        return 1;
    }
    if (strstr(body, "decision=deny\n") != NULL) {
        *allowedOut = 0;
        return 1;
    }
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
