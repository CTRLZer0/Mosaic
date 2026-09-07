#include "MosaicAOTPTY.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>
#include "../../../src/compatibility/shims/ios/system/MosaicVirtualTTY.h"


struct MosaicRunnerPTY {
    int masterFD;
    int slaveFD;
    int outputFD;
    int inputFD;
    int resizeFD;
    int savedStdin;
    int savedStdout;
    int savedStderr;
    off_t inputOffset;
    off_t resizeOffset;
    atomic_bool stopping;
    pthread_t outputThread;
    pthread_t controlThread;
    int outputThreadStarted;
    int controlThreadStarted;
    int attached;
    MosaicVirtualTTYState state;
};

static int MosaicWriteAll(int fd, const void* bytes, size_t length) {
    const unsigned char* cursor = (const unsigned char*)bytes;
    while (length != 0) {
        ssize_t written = write(fd, cursor, length);
        if (written > 0) {
            cursor += (size_t)written;
            length -= (size_t)written;
            continue;
        }
        if (written < 0 && errno == EINTR) continue;
        return -1;
    }
    return 0;
}

static void* MosaicPTYOutputPump(void* opaque) {
    MosaicRunnerPTY* pty = (MosaicRunnerPTY*)opaque;
    unsigned char buffer[8192];
    for (;;) {
        ssize_t count = read(pty->masterFD, buffer, sizeof(buffer));
        if (count > 0) {
            if (MosaicWriteAll(pty->outputFD, buffer, (size_t)count) != 0) break;
            continue;
        }
        if (count < 0 && errno == EINTR) continue;
        if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            usleep(5000);
            continue;
        }
        break;
    }
    atomic_store_explicit(&pty->state.outputDrained, true, memory_order_release);
    return NULL;
}

static void MosaicPTYApplyResize(MosaicRunnerPTY* pty, uint32_t columns, uint32_t rows) {
    if (columns == 0 || rows == 0 || columns > 1000 || rows > 1000) return;
    struct winsize size = {0};
    size.ws_col = (unsigned short)columns;
    size.ws_row = (unsigned short)rows;
    pthread_mutex_lock(&pty->state.lock);
    pty->state.window = size;
    pthread_mutex_unlock(&pty->state.lock);
}

static void MosaicPTYPumpInput(MosaicRunnerPTY* pty) {
    unsigned char buffer[4096];
    for (;;) {
        ssize_t count = pread(pty->inputFD, buffer, sizeof(buffer), pty->inputOffset);
        if (count > 0) {
            if (MosaicWriteAll(pty->masterFD, buffer, (size_t)count) != 0) return;
            pty->inputOffset += count;
            continue;
        }
        if (count < 0 && errno == EINTR) continue;
        return;
    }
}

static void MosaicPTYPumpResize(MosaicRunnerPTY* pty) {
    uint32_t record[2];
    for (;;) {
        ssize_t count = pread(pty->resizeFD, record, sizeof(record), pty->resizeOffset);
        if (count == (ssize_t)sizeof(record)) {
            MosaicPTYApplyResize(pty, record[0], record[1]);
            pty->resizeOffset += (off_t)sizeof(record);
            continue;
        }
        if (count < 0 && errno == EINTR) continue;
        return;
    }
}

static void* MosaicPTYControlPump(void* opaque) {
    MosaicRunnerPTY* pty = (MosaicRunnerPTY*)opaque;
    while (!atomic_load_explicit(&pty->stopping, memory_order_acquire)) {
        MosaicPTYPumpInput(pty);
        MosaicPTYPumpResize(pty);
        usleep(10000);
    }
    // One final pass avoids dropping bytes appended just before process exit.
    MosaicPTYPumpInput(pty);
    MosaicPTYPumpResize(pty);
    return NULL;
}

static void MosaicPTYCloseFD(int* fd) {
    if (*fd >= 0) close(*fd);
    *fd = -1;
}

static void MosaicPTYDiagnostic(const char* step) {
    char buffer[192];
    int saved = errno;
    int count = snprintf(buffer, sizeof(buffer),
                         "[MosaicPTY] %s failed errno=%d (%s)\n",
                         step, saved, strerror(saved));
    if (count > 0) (void)write(STDERR_FILENO, buffer, (size_t)count);
}

MosaicRunnerPTY* mosaicRunnerPTYCreateWithTransportFDs(int outputFD,
                                                       int inputFD,
                                                       int resizeFD,
                                                       uint32_t columns,
                                                       uint32_t rows) {
    if (outputFD < 0 || inputFD < 0 || resizeFD < 0) { errno = EBADF; return NULL; }
    MosaicRunnerPTY* pty = (MosaicRunnerPTY*)calloc(1, sizeof(*pty));
    if (pty == NULL) return NULL;
    pty->masterFD = pty->slaveFD = pty->outputFD = pty->inputFD = pty->resizeFD = -1;
    pty->savedStdin = pty->savedStdout = pty->savedStderr = -1;
    atomic_init(&pty->stopping, false);

    // Transport descriptors belong to the runner control-plane and are opened
    // by Foundation before guest VFS interposition is relevant. Duplicate them
    // so this backend has a self-contained lifecycle.
    pty->outputFD = dup(outputFD);
    pty->inputFD = dup(inputFD);
    pty->resizeFD = dup(resizeFD);
    if (pty->outputFD < 0 || pty->inputFD < 0 || pty->resizeFD < 0) {
        MosaicPTYDiagnostic("transport-fd-dup");
        mosaicRunnerPTYRestoreAndDestroy(pty);
        return NULL;
    }

    int pair[2] = {-1, -1};
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0) {
        MosaicPTYDiagnostic("socketpair");
        free(pty);
        return NULL;
    }
    pty->masterFD = pair[0];
    pty->slaveFD = pair[1];
#ifdef SO_NOSIGPIPE
    int noSigPipe = 1;
    (void)setsockopt(pty->masterFD, SOL_SOCKET, SO_NOSIGPIPE, &noSigPipe, sizeof(noSigPipe));
    (void)setsockopt(pty->slaveFD, SOL_SOCKET, SO_NOSIGPIPE, &noSigPipe, sizeof(noSigPipe));
#endif

    memset(&pty->state, 0, sizeof(pty->state));
    pty->state.magic = MOSAIC_VTTY_MAGIC;
    (void)pthread_mutex_init(&pty->state.lock, NULL);
    pty->state.attributes.c_iflag = ICRNL | IXON;
    pty->state.attributes.c_oflag = OPOST | ONLCR;
    pty->state.attributes.c_cflag = CREAD | CS8 | HUPCL;
    pty->state.attributes.c_lflag = ECHO | ECHOE | ECHOK | ICANON | ISIG | IEXTEN;
    pty->state.attributes.c_cc[VEOF] = 4;
    pty->state.attributes.c_cc[VEOL] = _POSIX_VDISABLE;
    pty->state.attributes.c_cc[VERASE] = 0x7f;
    pty->state.attributes.c_cc[VINTR] = 3;
    pty->state.attributes.c_cc[VKILL] = 21;
    pty->state.attributes.c_cc[VQUIT] = 28;
    pty->state.attributes.c_cc[VSTART] = 17;
    pty->state.attributes.c_cc[VSTOP] = 19;
    pty->state.attributes.c_cc[VSUSP] = 26;
    pty->state.attributes.c_cc[VMIN] = 1;
    pty->state.attributes.c_cc[VTIME] = 0;
    pty->state.window.ws_col = (unsigned short)(columns == 0 ? 80 : columns);
    pty->state.window.ws_row = (unsigned short)(rows == 0 ? 24 : rows);
    pty->state.foregroundPgrp = getpgrp();
    struct stat slaveStat = {0};
    if (fstat(pty->slaveFD, &slaveStat) == 0) {
        pty->state.device = slaveStat.st_dev;
        pty->state.inode = slaveStat.st_ino;
    }
    atomic_init(&pty->state.outputDrained, false);

    char contextValue[2 + sizeof(uintptr_t) * 2 + 1];
    snprintf(contextValue, sizeof(contextValue), "%llx",
             (unsigned long long)(uintptr_t)&pty->state);
    setenv(MOSAIC_VTTY_CONTEXT_ENV, contextValue, 1);
    setenv("MOSAIC_VTTY", "1", 1);

    int threadStatus = pthread_create(&pty->outputThread, NULL, MosaicPTYOutputPump, pty);
    if (threadStatus != 0) {
        errno = threadStatus;
        MosaicPTYDiagnostic("output-thread");
        mosaicRunnerPTYRestoreAndDestroy(pty);
        return NULL;
    }
    pty->outputThreadStarted = 1;
    threadStatus = pthread_create(&pty->controlThread, NULL, MosaicPTYControlPump, pty);
    if (threadStatus != 0) {
        errno = threadStatus;
        MosaicPTYDiagnostic("control-thread");
        mosaicRunnerPTYRestoreAndDestroy(pty);
        return NULL;
    }
    pty->controlThreadStarted = 1;
    return pty;
}

int mosaicRunnerPTYAttach(MosaicRunnerPTY* pty) {
    if (pty == NULL || pty->attached) return -1;
    pty->savedStdin = dup(STDIN_FILENO);
    pty->savedStdout = dup(STDOUT_FILENO);
    pty->savedStderr = dup(STDERR_FILENO);
    if (pty->savedStdin < 0 || pty->savedStdout < 0 || pty->savedStderr < 0) return -1;

    fflush(NULL);
    if (dup2(pty->slaveFD, STDIN_FILENO) < 0 ||
        dup2(pty->slaveFD, STDOUT_FILENO) < 0 ||
        dup2(pty->slaveFD, STDERR_FILENO) < 0) return -1;
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    pty->attached = 1;
    return 0;
}

void mosaicRunnerPTYRestoreAndDestroy(MosaicRunnerPTY* pty) {
    if (pty == NULL) return;
    if (pty->attached) {
        fflush(NULL);
        if (pty->savedStdin >= 0) (void)dup2(pty->savedStdin, STDIN_FILENO);
        if (pty->savedStdout >= 0) (void)dup2(pty->savedStdout, STDOUT_FILENO);
        if (pty->savedStderr >= 0) (void)dup2(pty->savedStderr, STDERR_FILENO);
        pty->attached = 0;
    }
    MosaicPTYCloseFD(&pty->savedStdin);
    MosaicPTYCloseFD(&pty->savedStdout);
    MosaicPTYCloseFD(&pty->savedStderr);

    atomic_store_explicit(&pty->stopping, true, memory_order_release);
    if (pty->controlThreadStarted) pthread_join(pty->controlThread, NULL);
    MosaicPTYCloseFD(&pty->slaveFD);
    if (pty->outputThreadStarted) pthread_join(pty->outputThread, NULL);
    MosaicPTYCloseFD(&pty->masterFD);
    if (pty->outputFD >= 0) (void)fsync(pty->outputFD);
    MosaicPTYCloseFD(&pty->outputFD);
    MosaicPTYCloseFD(&pty->inputFD);
    MosaicPTYCloseFD(&pty->resizeFD);
    unsetenv(MOSAIC_VTTY_CONTEXT_ENV);
    unsetenv("MOSAIC_VTTY");
    if (pty->state.magic == MOSAIC_VTTY_MAGIC) {
        pty->state.magic = 0;
        (void)pthread_mutex_destroy(&pty->state.lock);
    }
    free(pty);
}
