/*
 * Mosaic — libSystem compatibility facade
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: iOS system SDK compatibility shim.
 * Changelog:
 * - 2026-08-31 — bridge the macOS syslog$DARWIN_EXTSN ABI to iOS vsyslog.
 * - 2026-08-29 — attach broker-backed posix_spawn/wait virtualization.
 * - 2026-08-29 — virtualize desktop userland paths under MOSAIC_CLI_ROOT.
 * - 2026-08-29 — attach the native socket/network policy compatibility surface.
 * - 2026-08-27 — moved into shared compatibility layer; added virtual CLI process bridge.
 */

#include <libkern/OSCacheControl.h>
#include <mach-o/dyld.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <unistd.h>
#include <spawn.h>
#include <stdio.h>
#include <stdarg.h>
#include <syslog.h>

#include <stdint.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include <mosaic/process/CommandRuntimeC.h>
#include "MosaicVirtualTTY.h"
#include "MosaicSandboxRuntimeConfig.h"

typedef void (*MosaicExitFunction)(int);

typedef int (*MosaicOpenFunction)(const char*, int, ...);
typedef int (*MosaicCloseFunction)(int);
typedef int (*MosaicRenameFunction)(const char*, const char*);
typedef int (*MosaicUnlinkFunction)(const char*);
typedef ssize_t (*MosaicWriteFunction)(int, const void*, size_t);
typedef int (*MosaicFsyncFunction)(int);

typedef struct MosaicNativeFileAPI {
    MosaicOpenFunction open;
    MosaicCloseFunction close;
    MosaicRenameFunction rename;
    MosaicUnlinkFunction unlink;
    MosaicWriteFunction write;
    MosaicFsyncFunction fsync;
} MosaicNativeFileAPI;

static int mosaicResolveNativeFileAPI(MosaicNativeFileAPI* api) {
    if (api == NULL) return 0;
    memset(api, 0, sizeof(*api));
    void* libSystem = dlopen("/usr/lib/libSystem.B.dylib", RTLD_LAZY | RTLD_NOLOAD);
    if (libSystem == NULL) libSystem = dlopen("/usr/lib/libSystem.B.dylib", RTLD_LAZY);
    if (libSystem == NULL) return 0;
    api->open = (MosaicOpenFunction)dlsym(libSystem, "open");
    api->close = (MosaicCloseFunction)dlsym(libSystem, "close");
    api->rename = (MosaicRenameFunction)dlsym(libSystem, "rename");
    api->unlink = (MosaicUnlinkFunction)dlsym(libSystem, "unlink");
    api->write = (MosaicWriteFunction)dlsym(libSystem, "write");
    api->fsync = (MosaicFsyncFunction)dlsym(libSystem, "fsync");
    return api->open && api->close && api->rename && api->unlink && api->write && api->fsync;
}

static MosaicExitFunction mosaicNativeExit(const char* symbol) {
    void* libSystem = dlopen("/usr/lib/libSystem.B.dylib", RTLD_LAZY | RTLD_NOLOAD);
    if (libSystem == NULL) libSystem = dlopen("/usr/lib/libSystem.B.dylib", RTLD_LAZY);
    if (libSystem != NULL) {
        MosaicExitFunction resolved = (MosaicExitFunction)dlsym(libSystem, symbol);
        if (resolved != NULL) return resolved;
    }
    return (MosaicExitFunction)dlsym(RTLD_NEXT, symbol);
}

static void mosaicLogProcessExit(const char* symbol, int status) {
    char message[96];
    int length = snprintf(message, sizeof(message),
                          "[MosaicSys] guest called %s(%d)\n", symbol, status);
    if (length > 0) {
        size_t count = (size_t)length < sizeof(message) ? (size_t)length : sizeof(message) - 1;
        (void)write(STDERR_FILENO, message, count);
    }
}

static int mosaicParseUnsignedEnvironment(const char* name, unsigned long long* valueOut) {
    const char* raw = getenv(name);
    if (raw == NULL || raw[0] == '\0' || valueOut == NULL) return 0;
    unsigned long long value = 0;
    for (const unsigned char* cursor = (const unsigned char*)raw; *cursor != '\0'; ++cursor) {
        if (*cursor < '0' || *cursor > '9') return 0;
        const unsigned digit = (unsigned)(*cursor - '0');
        if (value > (ULLONG_MAX - digit) / 10ULL) return 0;
        value = value * 10ULL + digit;
    }
    *valueOut = value;
    return 1;
}

static int mosaicPublishHostedProcessExit(int status) {
    const char* responsePath = mosaicSandboxConfigValue("MOSAIC_RUNNER_RESPONSE_PATH");
    unsigned long long slot = 0;
    unsigned long long generation = 0;
    if (responsePath == NULL || responsePath[0] != '/' ||
        strstr(responsePath, "/MosaicRunner/responses/") == NULL ||
        !mosaicParseUnsignedEnvironment("MOSAIC_RUNNER_SLOT", &slot) ||
        !mosaicParseUnsignedEnvironment("MOSAIC_RUNNER_GENERATION", &generation)) {
        return 0;
    }

    char temporaryPath[PATH_MAX];
    int temporaryLength = snprintf(temporaryPath, sizeof(temporaryPath),
                                   "%s.exit.%ld.tmp", responsePath, (long)getpid());
    if (temporaryLength <= 0 || (size_t)temporaryLength >= sizeof(temporaryPath)) return 0;

    char plist[2048];
    int plistLength = snprintf(
        plist, sizeof(plist),
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
        "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
        "<plist version=\"1.0\"><dict>"
        "<key>state</key><string>completed</string>"
        "<key>title</key><string>Guest terminato</string>"
        "<key>message</key><string>Exit code %d</string>"
        "<key>exitCode</key><integer>%d</integer>"
        "<key>runnerSlot</key><integer>%llu</integer>"
        "<key>runnerGeneration</key><integer>%llu</integer>"
        "</dict></plist>\n",
        status, status, slot, generation);
    if (plistLength <= 0 || (size_t)plistLength >= sizeof(plist)) return 0;

    // responsePath belongs to the runner control-plane, not the guest VFS.
    // Never route these operations through Mosaic's interposed POSIX surface.
    MosaicNativeFileAPI nativeFile;
    if (!mosaicResolveNativeFileAPI(&nativeFile)) return 0;
    (void)nativeFile.unlink(temporaryPath);
    int temporaryFlags = O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC;
#ifdef O_NOFOLLOW
    temporaryFlags |= O_NOFOLLOW;
#endif
    int fd = nativeFile.open(temporaryPath, temporaryFlags, 0600);
    if (fd < 0) return 0;
    size_t offset = 0;
    while (offset < (size_t)plistLength) {
        ssize_t written = nativeFile.write(fd, plist + offset, (size_t)plistLength - offset);
        if (written <= 0) {
            nativeFile.close(fd);
            nativeFile.unlink(temporaryPath);
            return 0;
        }
        offset += (size_t)written;
    }
    (void)nativeFile.fsync(fd);
    if (nativeFile.close(fd) != 0 || nativeFile.rename(temporaryPath, responsePath) != 0) {
        nativeFile.unlink(temporaryPath);
        return 0;
    }
    return 1;
}

static void mosaicTerminateHostedProcess(const char* symbol, int status, int flushStreams)
    __attribute__((noreturn));
static void mosaicTerminateHostedProcess(const char* symbol, int status, int flushStreams) {
    mosaicLogProcessExit(symbol, status);
    if (flushStreams) fflush(NULL);
    mosaic_vtty_prepare_process_exit();
    (void)fsync(STDOUT_FILENO);
    (void)fsync(STDERR_FILENO);
    int published = mosaicPublishHostedProcessExit(status);

    MosaicExitFunction nativeExit = mosaicNativeExit("_exit");
    if (nativeExit != NULL) nativeExit(published ? status : 126);
    __builtin_trap();
}

__attribute__((used, visibility("default"), noreturn))
void _exit(int status) {
    mosaicTerminateHostedProcess("_exit", status, 0);
}

__attribute__((used, visibility("default"), noreturn))
void exit(int status) {
    mosaicTerminateHostedProcess("exit", status, 1);
}

int _NSGetExecutablePath(char* buffer, uint32_t* bufferSize) {
    char guestPath[PATH_MAX];
    if (!mosaicRuntimeCopyGuestExecutablePath(guestPath, sizeof(guestPath))) {
        snprintf(guestPath, sizeof(guestPath), "%s",
                 "/MosaicGuest.app/Contents/MacOS/MosaicGuest");
    }
    const size_t required = strlen(guestPath) + 1;
    if (bufferSize == NULL) return -1;
    if (buffer == NULL || *bufferSize < required) {
        *bufferSize = (uint32_t)required;
        return -1;
    }
    memcpy(buffer, guestPath, required);
    *bufferSize = (uint32_t)required;
    return 0;
}

__attribute__((visibility("default")))
int pthread_jit_write_protect_supported_np(void) { return 0; }

__attribute__((visibility("default")))
void pthread_jit_write_protect_np(int enabled) { (void)enabled; }

__attribute__((used, visibility("default")))
int responsibility_get_pid_responsible_for_pid(pid_t pid, pid_t* responsiblePid) {
    if (responsiblePid != NULL) *responsiblePid = pid;
    return 0;
}

__attribute__((used, visibility("default")))
int responsibility_spawnattrs_setdisclaim(posix_spawnattr_t attributes, int disclaim) {
    (void)attributes;
    (void)disclaim;
    return 0;
}

__attribute__((used, visibility("default")))
int system(const char* command) {
    return mosaic_command_system(command);
}

__attribute__((used, visibility("default")))
FILE* popen(const char* command, const char* mode) {
    return mosaic_command_popen(command, mode);
}

__attribute__((used, visibility("default")))
int pclose(FILE* stream) {
    return mosaic_command_pclose(stream);
}

// macOS 10.13+ clients bind syslog through this versioned symbol. The iOS
// shared cache exports only the unversioned entry point, so MSys must provide
// the desktop spelling explicitly for patched guest libraries.
__attribute__((used, visibility("default")))
void mosaic_syslog_darwin_extsn(int priority, const char* format, ...)
    __asm("_syslog$DARWIN_EXTSN");

void mosaic_syslog_darwin_extsn(int priority, const char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    vsyslog(priority, format, arguments);
    va_end(arguments);
}

// Private implementation includes keep MosaicSys as one explicit XcodeGen
// source while the policy surfaces remain independently reviewable.
#include "MosaicPathTranslation.c"
#include "MosaicPathCompat.c"
#include "MosaicNetworkCompat.c"
#include "MosaicSpawnCompat.c"
#include "MosaicVirtualTTYCompat.c"

// GCC/Clang compiler-rt compatibility. Desktop CLI binaries may import
// `__clear_cache(start, end)` when they generate or patch executable stubs.
// iOS exposes the equivalent cache maintenance primitive through libkern.
__attribute__((used, visibility("default")))
void __clear_cache(void* start, void* end) {
    if (start == NULL || end == NULL || end <= start) return;
    sys_icache_invalidate(start, (size_t)((char*)end - (char*)start));
}
