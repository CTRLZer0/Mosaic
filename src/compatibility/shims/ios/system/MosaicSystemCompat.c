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

#include <mach-o/dyld.h>
#include <dlfcn.h>
#include <unistd.h>
#include <spawn.h>
#include <stdio.h>
#include <stdarg.h>
#include <syslog.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <mosaic/process/CommandRuntimeC.h>

typedef void (*MosaicExitFunction)(int);

static MosaicExitFunction mosaicNativeExit(const char* symbol) {
    static MosaicExitFunction nativeExit;
    if (nativeExit == NULL) {
        nativeExit = (MosaicExitFunction)dlsym(RTLD_NEXT, symbol);
    }
    return nativeExit;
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

__attribute__((used, visibility("default"), noreturn))
void _exit(int status) {
    mosaicLogProcessExit("_exit", status);
    MosaicExitFunction nativeExit = mosaicNativeExit("_exit");
    if (nativeExit != NULL) nativeExit(status);
    __builtin_trap();
}

__attribute__((used, visibility("default"), noreturn))
void exit(int status) {
    mosaicLogProcessExit("exit", status);
    MosaicExitFunction nativeExit = mosaicNativeExit("exit");
    if (nativeExit != NULL) nativeExit(status);
    __builtin_trap();
}

int _NSGetExecutablePath(char* buffer, uint32_t* bufferSize) {
    const char* guestPath = getenv("MOSAIC_GUEST_EXECUTABLE_PATH");
    if (guestPath == NULL || guestPath[0] == '\0') {
        guestPath = "/MosaicGuest.app/Contents/MacOS/MosaicGuest";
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
#include "MosaicPathCompat.c"
#include "MosaicNetworkCompat.c"
#include "MosaicSpawnCompat.c"
