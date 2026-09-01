/*
 * Mosaic — in-process command stand-in.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: dlopen'd dylib that terminates like packaged posix-tools (awk/curl).
 */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

int mosaic_victim_exit(int status) {
    fprintf(stderr, "[victim] calling exit(%d)\n", status);
    fflush(stderr);
    exit(status);
    return 99;
}

int mosaic_victim_underline_exit(int status) {
    fprintf(stderr, "[victim] calling _exit(%d)\n", status);
    fflush(stderr);
    _exit(status);
    return 99;
}

int mosaic_victim_abort(void) {
    fprintf(stderr, "[victim] calling abort()\n");
    fflush(stderr);
    abort();
    return 99;
}

int mosaic_victim_segv(void) {
    fprintf(stderr, "[victim] writing through a null pointer\n");
    fflush(stderr);
    *(volatile int*)0 = 1;
    return 99;
}

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;
    fprintf(stderr, "[victim] main calling exit(1) like awk without arguments\n");
    fflush(stderr);
    exit(1);
    return 0;
}
