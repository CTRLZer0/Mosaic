/* Exercise ordinary guest calls on the guarded ARM64 stack, without JIT. */
#include "MosaicAOTGuestStack.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static uintptr_t hostLocal;
static char* arguments[] = {"guest", "argument", NULL};
static char* environment[] = {"MOSAIC_STACK_TEST=1", NULL};
static unsigned calls;

static int guest(int argc, char** argv, char** envp) {
    volatile unsigned char local = 1;
    uintptr_t address = (uintptr_t)&local;
    uintptr_t distance = address > hostLocal ? address - hostLocal : hostLocal - address;
    if (argc != 2 || argv != arguments || envp != environment || distance < 1024 * 1024)
        abort();
    ++calls;
    return calls % 2 ? 73 : -19;
}

int main(void) {
    volatile unsigned char local = 2;
    hostLocal = (uintptr_t)&local;
    for (unsigned index = 0; index < 32; ++index) {
        int result = mosaicGuestRunOnLargeStack(guest, 2, arguments, environment);
        if (result != (index % 2 ? -19 : 73) || local != 2) return 1;
    }
    if (calls != 32 || mosaicGuestRunOnLargeStack(NULL, 0, NULL, NULL) != -1) return 1;
    puts("Guest stack arguments, stack switch and signed return values passed");
    return 0;
}
