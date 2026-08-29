/*
 * Mosaic — libSystem compatibility facade
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: iOS system SDK compatibility shim.
 * Changelog:
 * - 2026-08-29 — attach the native socket/network policy compatibility surface.
 * - 2026-08-27 — moved into shared compatibility layer; added virtual CLI process bridge.
 */

#include <mach-o/dyld.h>
#include <dlfcn.h>
#include <unistd.h>
#include <spawn.h>
#include <stdio.h>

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

// A guest exit must remain process-local in the eventual multi-process runner,
// but the current in-process bridge cannot let it silently kill the runner
// extension. Keep the native termination semantics and persist the exact call
// so post-mortem logs distinguish an explicit guest exit from a crash signal.
__attribute__((used, visibility("default"), noreturn))
void _exit(int status) {
    mosaicLogProcessExit("_exit", status);
    MosaicExitFunction nativeExit = mosaicNativeExit("_exit");
    if (nativeExit != NULL) {
        nativeExit(status);
    }
    __builtin_trap();
}

__attribute__((used, visibility("default"), noreturn))
void exit(int status) {
    mosaicLogProcessExit("exit", status);
    MosaicExitFunction nativeExit = mosaicNativeExit("exit");
    if (nativeExit != NULL) {
        nativeExit(status);
    }
    __builtin_trap();
}

// macOS launchers such as Chromium locate their main framework relative to
// their executable. Inside Mosaic the real process executable is MosaicAOT,
// so expose the staged guest path instead. Every other libSystem symbol is
// re-exported by this facade and remains native.
int _NSGetExecutablePath(char* buffer, uint32_t* bufferSize) {
    const char* guestPath = getenv("MOSAIC_GUEST_EXECUTABLE_PATH");
    if (guestPath == NULL || guestPath[0] == '\0') {
        guestPath = "/MosaicGuest.app/Contents/MacOS/MosaicGuest";
    }
    const size_t required = strlen(guestPath) + 1;
    if (bufferSize == NULL) {
        return -1;
    }
    if (buffer == NULL || *bufferSize < required) {
        *bufferSize = (uint32_t)required;
        return -1;
    }
    memcpy(buffer, guestPath, required);
    *bufferSize = (uint32_t)required;
    return 0;
}

// iOS does not expose the desktop pthread JIT controls through libSystem.
// Report the feature as unavailable so the guest selects its non-JIT path.
__attribute__((visibility("default")))
int pthread_jit_write_protect_supported_np(void) {
    return 0;
}

__attribute__((visibility("default")))
void pthread_jit_write_protect_np(int enabled) {
    (void)enabled;
}

// The responsibility APIs are advisory process-accounting hooks. iOS does not
// expose their desktop implementation, so preserve their status-only contract.
__attribute__((used, visibility("default")))
int responsibility_get_pid_responsible_for_pid(pid_t pid, pid_t* responsiblePid) {
    if (responsiblePid != NULL) {
        *responsiblePid = pid;
    }
    return 0;
}

__attribute__((used, visibility("default")))
int responsibility_spawnattrs_setdisclaim(posix_spawnattr_t attributes, int disclaim) {
    (void)attributes;
    (void)disclaim;
    return 0;
}

// Desktop applications often use these libc entry points as their entire
// terminal/process abstraction. Route them into Mosaic's bounded in-process
// CLI rather than letting libSystem attempt an iOS child process. Unknown
// commands remain unknown (status 127); the bridge never falls back to a host
// executable outside Mosaic's command provider model.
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

// Kept as a private implementation include so MosaicSys remains a single
// explicit XcodeGen source entry. The network surface forwards native sockets
// and only interposes policy-sensitive address boundaries.
#include "MosaicNetworkCompat.c"
