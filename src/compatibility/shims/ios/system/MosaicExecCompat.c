/*
 * Mosaic — in-process execve compatibility layer
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: translates desktop launcher handoffs into guest main-entry calls.
 * Changelog:
 * - 2026-08-28 — deny cross-guest/out-of-boundary exec handoffs by default.
 * - 2026-08-28 — added an in-process execve handoff for bundled launchers.
 */

#include <dlfcn.h>
#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "MosaicSandboxFastPath.h"
#include "MosaicSandboxPermissionGate.h"

typedef int (*MosaicGuestMain)(int, char**);
typedef int (*MosaicGuestFaultIn)(const char*);

static _Atomic int mosaicExecHandoffInProgress = 0;

static int mosaicRequestExecTargetFaultIn(const char* path) {
    dlerror();
    MosaicGuestFaultIn faultIn = (MosaicGuestFaultIn)dlsym(
        RTLD_DEFAULT, "mosaic_runner_request_guest_image_fault_in");
    const char* lookupError = dlerror();
    if (faultIn == NULL || lookupError != NULL) return 0;
    int repaired = faultIn(path);
    dlerror();
    return repaired;
}

static size_t mosaicArgumentCount(char* const argv[]) {
    if (argv == NULL) {
        return 0;
    }

    size_t count = 0;
    while (argv[count] != NULL && count < 4096) {
        count += 1;
    }
    return count;
}

static char** mosaicCopyArguments(const char* path, char* const argv[], size_t* countOut) {
    size_t count = mosaicArgumentCount(argv);
    if (count == 0) {
        count = 1;
    }

    char** copy = calloc(count + 1, sizeof(char*));
    if (copy == NULL) {
        return NULL;
    }

    for (size_t index = 0; index < count; index += 1) {
        const char* argument = (argv != NULL && argv[index] != NULL)
            ? argv[index]
            : path;
        copy[index] = strdup(argument);
        if (copy[index] == NULL) {
            for (size_t cleanup = 0; cleanup < index; cleanup += 1) {
                free(copy[cleanup]);
            }
            free(copy);
            return NULL;
        }
    }

    copy[count] = NULL;
    *countOut = count;
    return copy;
}

static void mosaicFreeArguments(char** argv, size_t count) {
    if (argv == NULL) {
        return;
    }
    for (size_t index = 0; index < count; index += 1) {
        free(argv[index]);
    }
    free(argv);
}

static void mosaicAdoptEnvironment(char* const envp[]) {
    if (envp == NULL) {
        return;
    }

    for (size_t index = 0; envp[index] != NULL && index < 4096; index += 1) {
        const char* assignment = envp[index];
        const char* separator = strchr(assignment, '=');
        if (separator == NULL || separator == assignment) {
            continue;
        }

        size_t nameLength = (size_t)(separator - assignment);
        if (nameLength > 4095) {
            continue;
        }

        char name[4096];
        memcpy(name, assignment, nameLength);
        name[nameLength] = '\0';
        setenv(name, separator + 1, 1);
    }
}

static int mosaicInProcessExecve(const char* path, char* const argv[], char* const envp[]) {
    if (path == NULL || path[0] == '\0') {
        errno = ENOENT;
        return -1;
    }

    if (mosaicSandboxFastPathAuditOnly() &&
        !mosaicSandboxFastPathWouldAllowExec(path)) {
        fprintf(stderr, "[MosaicSandboxAudit] would deny execve: %s\n", path);
        fflush(stderr);
    }

    if (!mosaicSandboxFastPathAllowsExec(path)) {
        if (!mosaicSandboxPermissionGate("execute", path)) {
            fprintf(stderr, "[MosaicSandbox] denied execve outside guest boundary: %s\n", path);
            fflush(stderr);
            errno = EPERM;
            return -1;
        }
        fprintf(stderr, "[MosaicSandbox] user-authorized execve: %s\n", path);
        fflush(stderr);
    }

    if (atomic_exchange(&mosaicExecHandoffInProgress, 1) != 0) {
        fprintf(stderr, "[MosaicSys] execve rejected during an active guest handoff: %s\n", path);
        fflush(stderr);
        errno = EBUSY;
        return -1;
    }

    size_t argumentCount = 0;
    char** guestArguments = mosaicCopyArguments(path, argv, &argumentCount);
    if (guestArguments == NULL) {
        atomic_store(&mosaicExecHandoffInProgress, 0);
        errno = ENOMEM;
        return -1;
    }

    // execve replaces the process environment. Apply the launcher's explicit
    // environment before loading the next image so its runtime sees the same
    // PREFIX, library paths, and Python configuration it would see on macOS.
    mosaicAdoptEnvironment(envp);
    setenv("MOSAIC_GUEST_EXECUTABLE_PATH", path, 1);

    fprintf(stderr, "[MosaicSys] in-process execve -> %s\n", path);
    fflush(stderr);

    void* handle = dlopen(path, RTLD_LAZY | RTLD_GLOBAL);
    if (handle == NULL && mosaicRequestExecTargetFaultIn(path)) {
        fprintf(stderr, "[MosaicSys] execve fault-in resolved -> retry %s\n", path);
        fflush(stderr);
        handle = dlopen(path, RTLD_LAZY | RTLD_GLOBAL);
    }
    if (handle == NULL) {
        const char* reason = dlerror();
        fprintf(stderr, "[MosaicSys] execve target load failed: %s%s%s\n",
                path,
                reason != NULL ? " (" : "",
                reason != NULL ? reason : "");
        if (reason != NULL) {
            fputc(')', stderr);
        }
        fputc('\n', stderr);
        fflush(stderr);
        mosaicFreeArguments(guestArguments, argumentCount);
        atomic_store(&mosaicExecHandoffInProgress, 0);
        errno = ENOEXEC;
        return -1;
    }

    dlerror();
    MosaicGuestMain guestMain = (MosaicGuestMain)dlsym(handle, "main");
    const char* symbolError = dlerror();
    if (guestMain == NULL || symbolError != NULL) {
        fprintf(stderr, "[MosaicSys] execve target has no main: %s%s%s\n",
                path,
                symbolError != NULL ? " (" : "",
                symbolError != NULL ? symbolError : "");
        if (symbolError != NULL) {
            fputc(')', stderr);
        }
        fputc('\n', stderr);
        fflush(stderr);
        mosaicFreeArguments(guestArguments, argumentCount);
        atomic_store(&mosaicExecHandoffInProgress, 0);
        errno = ENOEXEC;
        return -1;
    }

    int result = guestMain((int)argumentCount, guestArguments);
    fprintf(stderr, "[MosaicSys] execve target returned with status %d\n", result);
    fflush(stderr);
    mosaicFreeArguments(guestArguments, argumentCount);
    errno = ECHILD;
    return -1;
}

// Desktop launchers use execve to replace their bootstrap process with the
// real application binary. Mosaic keeps one host process for the guest, so
// loading that binary and entering its main function is the equivalent safe
// operation on iOS. The function intentionally never calls the host execve.
__attribute__((used, visibility("default")))
int execve(const char* path, char* const argv[], char* const envp[]) {
    return mosaicInProcessExecve(path, argv, envp);
}
