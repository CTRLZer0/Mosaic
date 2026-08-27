#include <mach-o/dyld.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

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

// macOS esporta da libsystem_pthread le API di write-protection JIT
// (pthread_jit_write_protect_np / _supported_np), usate da Chromium per il
// JIT; iOS non le espone ai processi senza entitlement JIT, quindi il
// re-export di libSystem in MSys non può fornirle. Stub inerti: il guest si
// carica e Chromium, vedendo "non supportato", evita il percorso JIT.
__attribute__((visibility("default")))
int pthread_jit_write_protect_supported_np(void) {
    return 0;
}

__attribute__((visibility("default")))
void pthread_jit_write_protect_np(int enabled) {
    (void)enabled;
}


// ===== GENERATED-STUB-BLOCK-BEGIN =====
/* ---- funzioni stub (generate) ---- */
__attribute__((used, visibility("default"))) void* responsibility_get_pid_responsible_for_pid(void) { return 0; }
__attribute__((used, visibility("default"))) void* responsibility_spawnattrs_setdisclaim(void) { return 0; }
// ===== GENERATED-STUB-BLOCK-END =====
