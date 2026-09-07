/*
 * Mosaic — Darwin process-global context virtualization.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#ifndef MOSAIC_RUNTIME_DARWIN_PROCESS_CONTEXT_H
#define MOSAIC_RUNTIME_DARWIN_PROCESS_CONTEXT_H

#include <crt_externs.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct MosaicDarwinProcessGlobals {
    int* argcPointer;
    char*** argvPointer;
    char*** environPointer;
    int savedArgc;
    char** savedArgv;
    char** savedEnviron;
    char savedProgramName[256];
    unsigned hadProgramName : 1;
    unsigned active : 1;
} MosaicDarwinProcessGlobals;

static inline char** mosaicDarwinEffectiveEnvironment(char** requestedEnvironment) {
    static char* emptyEnvironment[] = {NULL};
    if (requestedEnvironment != NULL) return requestedEnvironment;
    char*** processEnvironment = _NSGetEnviron();
    if (processEnvironment != NULL && *processEnvironment != NULL)
        return *processEnvironment;
    return emptyEnvironment;
}

static inline void mosaicDarwinInstallProcessGlobals(
    MosaicDarwinProcessGlobals* globals, int argc, char** argv, char** envp) {
    if (globals == NULL) return;
    memset(globals, 0, sizeof(*globals));

    globals->argcPointer = _NSGetArgc();
    globals->argvPointer = _NSGetArgv();
    globals->environPointer = _NSGetEnviron();
    if (globals->argcPointer != NULL) {
        globals->savedArgc = *globals->argcPointer;
        *globals->argcPointer = argc;
    }
    if (globals->argvPointer != NULL) {
        globals->savedArgv = *globals->argvPointer;
        *globals->argvPointer = argv;
    }

    char** effectiveEnvironment = mosaicDarwinEffectiveEnvironment(envp);
    if (globals->environPointer != NULL) {
        globals->savedEnviron = *globals->environPointer;
        *globals->environPointer = effectiveEnvironment;
    }

    const char* currentProgramName = getprogname();
    if (currentProgramName != NULL) {
        const size_t length = strlen(currentProgramName);
        const size_t copyLength = length < sizeof(globals->savedProgramName) - 1
            ? length : sizeof(globals->savedProgramName) - 1;
        memcpy(globals->savedProgramName, currentProgramName, copyLength);
        globals->savedProgramName[copyLength] = '\0';
        globals->hadProgramName = 1;
    }

    if (argv != NULL && argv[0] != NULL && argv[0][0] != '\0') {
        const char* leaf = strrchr(argv[0], '/');
        setprogname(leaf != NULL ? leaf + 1 : argv[0]);
    }
    globals->active = 1;
}

static inline void mosaicDarwinRestoreProcessGlobals(MosaicDarwinProcessGlobals* globals) {
    if (globals == NULL || !globals->active) return;
    if (globals->environPointer != NULL) *globals->environPointer = globals->savedEnviron;
    if (globals->argvPointer != NULL) *globals->argvPointer = globals->savedArgv;
    if (globals->argcPointer != NULL) *globals->argcPointer = globals->savedArgc;
    if (globals->hadProgramName) setprogname(globals->savedProgramName);
    globals->active = 0;
}

#ifdef __cplusplus
}
#endif
#endif /* MOSAIC_RUNTIME_DARWIN_PROCESS_CONTEXT_H */
