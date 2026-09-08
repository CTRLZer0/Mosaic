/* Exercise ordinary guest calls on the guarded ARM64 stack, without JIT. */
#include "MosaicAOTGuestStack.h"
#include <crt_externs.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

static uintptr_t hostLocal;
static char* arguments[] = {"guest", "argument", NULL};
static char* environment[] = {"MOSAIC_STACK_TEST=1", NULL};
static char* apple[] = {"executable_path=/guest", NULL};
static unsigned calls;

static int guest(int argc, char** argv, char** envp, char** appleVector) {
    volatile unsigned char local = 1;
    uintptr_t address = (uintptr_t)&local;
    uintptr_t distance = address > hostLocal ? address - hostLocal : hostLocal - address;
    if (argc != 2 || argv != arguments || envp != environment || appleVector != apple ||
        distance < 1024 * 1024 || _NSGetArgc() == NULL || *_NSGetArgc() != argc ||
        _NSGetArgv() == NULL || *_NSGetArgv() != argv || _NSGetEnviron() == NULL ||
        *_NSGetEnviron() != envp || strcmp(getprogname(), "guest") != 0)
        abort();
    ++calls;
    return calls % 2 ? 73 : -19;
}

int main(void) {
    if (mosaicGuestEffectiveStackBytes(0) < ((size_t)64 << 20)) return 10;
    if (mosaicGuestEffectiveStackBytes((uint64_t)128 << 20) < ((size_t)128 << 20)) return 11;
    if (mosaicGuestEffectiveStackBytes(UINT64_MAX) > ((size_t)512 << 20)) return 12;
    volatile unsigned char local = 2;
    hostLocal = (uintptr_t)&local;
    for (unsigned index = 0; index < 32; ++index) {
        int result = mosaicGuestRunOnLargeStack(guest, 2, arguments, environment, apple);
        if (result != (index % 2 ? -19 : 73) || local != 2) return 1;
    }
    if (calls != 32 || mosaicGuestRunOnLargeStack(NULL, 0, NULL, NULL, NULL) != -1) return 1;
    puts("Guest stack arguments, stack switch and signed return values passed");
    return 0;
}
