#include <stdio.h>
#include <stdlib.h>

__attribute__((constructor)) static void mosaic_safe_ctor(void) {
    const char* marker = getenv("MOSAIC_DLOPEN_MARKER");
    if (marker == NULL) return;
    FILE* file = fopen(marker, "w");
    if (file == NULL) return;
    fputs("SAFE", file);
    fclose(file);
}

__attribute__((visibility("default")))
int mosaic_dlopen_fixture_value(void) { return 1; }
