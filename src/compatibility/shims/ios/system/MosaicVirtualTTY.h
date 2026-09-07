#pragma once

#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <termios.h>

#define MOSAIC_VTTY_MAGIC UINT64_C(0x4d4f534149435454)
#define MOSAIC_VTTY_CONTEXT_ENV "MOSAIC_VTTY_CONTEXT"

typedef struct MosaicVirtualTTYState {
    uint64_t magic;
    pthread_mutex_t lock;
    struct termios attributes;
    struct winsize window;
    pid_t foregroundPgrp;
    dev_t device;
    ino_t inode;
    atomic_bool outputDrained;
} MosaicVirtualTTYState;

#ifdef __cplusplus
extern "C" {
#endif
void mosaic_vtty_prepare_process_exit(void);
#ifdef __cplusplus
}
#endif
