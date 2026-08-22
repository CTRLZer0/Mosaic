#include <stdio.h>

static int answer = 40;
static int* selected_answer = &answer;
static int initialized = 0;

__attribute__((constructor)) static void initialize_legacy_guest(void) {
    initialized = 1;
    puts("Legacy guest dylib initialized");
}

int mosaic_legacy_answer(void) {
    return initialized ? *selected_answer + 2 : -1;
}
