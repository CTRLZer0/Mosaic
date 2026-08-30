/*
 * Mosaic — in-process CLI termination diagnostic.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: reproduces GenericDarwinCLIProvider (dlopen + call main/exit)
 *         inside a throwaway host, with and without mosaic_embedded_exit_run.
 */
#include "MosaicEmbeddedExit.h"

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef int (*VictimInt)(int);
typedef int (*VictimVoid)(void);
typedef int (*VictimMain)(int, char**);

static void* loadVictim(void) {
    const char* path = getenv("MOSAIC_VICTIM_DYLIB");
    if (path == NULL || path[0] == '\0') {
        fprintf(stderr, "host: MOSAIC_VICTIM_DYLIB is missing\n");
        return NULL;
    }
    void* handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (handle == NULL) {
        fprintf(stderr, "host: dlopen(%s): %s\n", path, dlerror());
    }
    return handle;
}

static int runGuarded(int (*fn)(void*), void* context, const char* name) {
    fprintf(stdout, "RUN guarded %s\n", name);
    fflush(stdout);
    const int status = mosaic_embedded_exit_run(fn, context);
    fprintf(stdout, "RESULT guarded %s status=%d host=alive\n", name, status);
    fflush(stdout);
    return status;
}

static int callExit(void* context) {
    VictimInt fn = (VictimInt)context;
    return fn(42);
}

static int callUnderline(void* context) {
    VictimInt fn = (VictimInt)context;
    return fn(43);
}

static int callAbort(void* context) {
    VictimVoid fn = (VictimVoid)context;
    return fn();
}

static int callSegv(void* context) {
    VictimVoid fn = (VictimVoid)context;
    return fn();
}

static int callMain(void* context) {
    VictimMain fn = (VictimMain)context;
    char* argv[] = {"awk", NULL};
    return fn(1, argv);
}

static int callSameImageExit(void* context) {
    (void)context;
    fprintf(stderr, "[host] same-image exit(7)\n");
    fflush(stderr);
    exit(7);
    return 99;
}

static int runScenario(const char* scenario) {
    mosaic_embedded_exit_install();
    if (strcmp(scenario, "same-image-guarded-exit") == 0) {
        const int status = runGuarded(callSameImageExit, NULL, scenario);
        return status == 7 ? 0 : 1;
    }

    void* handle = loadVictim();
    if (handle == NULL) return 2;

    if (strcmp(scenario, "dylib-unguarded-exit") == 0) {
        VictimInt fn = (VictimInt)dlsym(handle, "mosaic_victim_exit");
        if (fn == NULL) {
            fprintf(stderr, "host: missing mosaic_victim_exit\n");
            return 2;
        }
        fprintf(stdout, "RUN unguarded dylib-exit — the process should die here\n");
        fflush(stdout);
        fn(42);
        fprintf(stdout, "RESULT unguarded dylib-exit host=alive (UNEXPECTED)\n");
        return 1;
    }

    if (strcmp(scenario, "dylib-guarded-exit") == 0) {
        VictimInt fn = (VictimInt)dlsym(handle, "mosaic_victim_exit");
        const int status = runGuarded(callExit, (void*)fn, scenario);
        return status == 42 ? 0 : 1;
    }
    if (strcmp(scenario, "dylib-guarded-underline-exit") == 0) {
        VictimInt fn = (VictimInt)dlsym(handle, "mosaic_victim_underline_exit");
        const int status = runGuarded(callUnderline, (void*)fn, scenario);
        return status == 43 ? 0 : 1;
    }
    if (strcmp(scenario, "dylib-guarded-abort") == 0) {
        VictimVoid fn = (VictimVoid)dlsym(handle, "mosaic_victim_abort");
        const int status = runGuarded(callAbort, (void*)fn, scenario);
        return status == (128 + 6) || status == 134 ? 0 : 1;
    }
    if (strcmp(scenario, "dylib-guarded-segv") == 0) {
        VictimVoid fn = (VictimVoid)dlsym(handle, "mosaic_victim_segv");
        const int status = runGuarded(callSegv, (void*)fn, scenario);
        return status == (128 + 11) || status == 139 ? 0 : 1;
    }
    if (strcmp(scenario, "dylib-guarded-main") == 0) {
        VictimMain fn = (VictimMain)dlsym(handle, "main");
        if (fn == NULL) {
            fprintf(stderr, "host: missing victim main: %s\n", dlerror());
            return 2;
        }
        const int status = runGuarded(callMain, (void*)fn, scenario);
        return status == 1 ? 0 : 1;
    }

    fprintf(stderr, "host: unknown scenario %s\n", scenario);
    return 2;
}

int main(int argc, char** argv) {
    const char* scenario = argc > 1 ? argv[1] : "dylib-guarded-main";
    fprintf(stdout, "HOST start scenario=%s\n", scenario);
    fflush(stdout);
    const int rc = runScenario(scenario);
    fprintf(stdout, "HOST finish scenario=%s rc=%d ALIVE\n", scenario, rc);
    fflush(stdout);
    return rc;
}
