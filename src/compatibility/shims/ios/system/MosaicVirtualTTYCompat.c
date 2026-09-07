/*
 * Mosaic — virtual TTY compatibility surface for sandboxed iOS runners.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * App Extensions cannot allocate /dev/ttys* (openpty returns EPERM), so the
 * runner supplies a full-duplex socket and this facade supplies Darwin TTY ABI
 * semantics to the guest. This is the canonical terminal backend, not a
 * command-specific compatibility path.
 */

#include "MosaicVirtualTTY.h"

#include <errno.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/ttycom.h>

static void* mosaicVTTYNativeSymbol(const char* symbol) {
    void* libSystem = dlopen("/usr/lib/libSystem.B.dylib", RTLD_LAZY | RTLD_NOLOAD);
    if (libSystem == NULL) libSystem = dlopen("/usr/lib/libSystem.B.dylib", RTLD_LAZY);
    if (libSystem != NULL) {
        void* resolved = dlsym(libSystem, symbol);
        if (resolved != NULL) return resolved;
    }
    return dlsym(RTLD_NEXT, symbol);
}

static MosaicVirtualTTYState* mosaicVTTYState(void) {
    const char* raw = getenv(MOSAIC_VTTY_CONTEXT_ENV);
    if (raw == NULL || raw[0] == '\0') return NULL;
    errno = 0;
    char* end = NULL;
    unsigned long long value = strtoull(raw, &end, 16);
    if (errno != 0 || end == raw || *end != '\0' || value == 0) return NULL;
    MosaicVirtualTTYState* state = (MosaicVirtualTTYState*)(uintptr_t)value;
    return state->magic == MOSAIC_VTTY_MAGIC ? state : NULL;
}

static MosaicVirtualTTYState* mosaicVTTYStateForFD(int fd) {
    MosaicVirtualTTYState* state = mosaicVTTYState();
    if (state == NULL || fd < 0) return NULL;
    if (fd >= STDIN_FILENO && fd <= STDERR_FILENO) return state;
    if (state->inode == 0) return NULL;
    struct stat info = {0};
    if (fstat(fd, &info) != 0) return NULL;
    return info.st_dev == state->device && info.st_ino == state->inode ? state : NULL;
}

static int mosaicVTTYCopyAttributes(MosaicVirtualTTYState* state, struct termios* out) {
    if (state == NULL || out == NULL) { errno = EINVAL; return -1; }
    pthread_mutex_lock(&state->lock);
    *out = state->attributes;
    pthread_mutex_unlock(&state->lock);
    return 0;
}

static int mosaicVTTYSetAttributes(MosaicVirtualTTYState* state, const struct termios* value) {
    if (state == NULL || value == NULL) { errno = EINVAL; return -1; }
    pthread_mutex_lock(&state->lock);
    state->attributes = *value;
    pthread_mutex_unlock(&state->lock);
    return 0;
}

void mosaic_vtty_prepare_process_exit(void) {
    MosaicVirtualTTYState* state = mosaicVTTYState();
    if (state == NULL) return;
    (void)shutdown(STDOUT_FILENO, SHUT_WR);
    for (unsigned attempt = 0; attempt < 100; ++attempt) {
        if (atomic_load_explicit(&state->outputDrained, memory_order_acquire)) return;
        usleep(2500);
    }
}

static void mosaicVTTYDrainInput(int fd) {
    unsigned char buffer[1024];
    for (;;) {
        ssize_t count = recv(fd, buffer, sizeof(buffer), MSG_DONTWAIT);
        if (count > 0) continue;
        if (count < 0 && errno == EINTR) continue;
        break;
    }
}

__attribute__((used, visibility("default")))
int isatty(int fd) {
    if (mosaicVTTYStateForFD(fd) != NULL) return 1;
    typedef int (*Native)(int);
    Native native = (Native)mosaicVTTYNativeSymbol("isatty");
    if (native != NULL) return native(fd);
    errno = ENOTTY;
    return 0;
}

__attribute__((used, visibility("default")))
int ttyname_r(int fd, char* buffer, size_t length) {
    if (mosaicVTTYStateForFD(fd) != NULL) {
        static const char name[] = "/dev/ttysMosaic";
        if (buffer == NULL || length < sizeof(name)) return ERANGE;
        memcpy(buffer, name, sizeof(name));
        return 0;
    }
    typedef int (*Native)(int, char*, size_t);
    Native native = (Native)mosaicVTTYNativeSymbol("ttyname_r");
    return native != NULL ? native(fd, buffer, length) : ENOTTY;
}

__attribute__((used, visibility("default")))
char* ttyname(int fd) {
    if (mosaicVTTYStateForFD(fd) != NULL) {
        static _Thread_local char name[] = "/dev/ttysMosaic";
        return name;
    }
    typedef char* (*Native)(int);
    Native native = (Native)mosaicVTTYNativeSymbol("ttyname");
    if (native != NULL) return native(fd);
    errno = ENOTTY;
    return NULL;
}

__attribute__((used, visibility("default")))
int tcgetattr(int fd, struct termios* value) {
    MosaicVirtualTTYState* state = mosaicVTTYStateForFD(fd);
    if (state != NULL) return mosaicVTTYCopyAttributes(state, value);
    typedef int (*Native)(int, struct termios*);
    Native native = (Native)mosaicVTTYNativeSymbol("tcgetattr");
    return native != NULL ? native(fd, value) : (errno = ENOTTY, -1);
}

__attribute__((used, visibility("default")))
int tcsetattr(int fd, int action, const struct termios* value) {
    MosaicVirtualTTYState* state = mosaicVTTYStateForFD(fd);
    if (state != NULL) {
        if (action != TCSANOW && action != TCSADRAIN && action != TCSAFLUSH) {
            errno = EINVAL; return -1;
        }
        if (action == TCSAFLUSH) mosaicVTTYDrainInput(fd);
        return mosaicVTTYSetAttributes(state, value);
    }
    typedef int (*Native)(int, int, const struct termios*);
    Native native = (Native)mosaicVTTYNativeSymbol("tcsetattr");
    return native != NULL ? native(fd, action, value) : (errno = ENOTTY, -1);
}

__attribute__((used, visibility("default")))
int tcdrain(int fd) {
    if (mosaicVTTYStateForFD(fd) != NULL) return 0;
    typedef int (*Native)(int);
    Native native = (Native)mosaicVTTYNativeSymbol("tcdrain");
    return native != NULL ? native(fd) : (errno = ENOTTY, -1);
}

__attribute__((used, visibility("default")))
int tcflush(int fd, int queue) {
    if (mosaicVTTYStateForFD(fd) != NULL) {
        if (queue != TCIFLUSH && queue != TCOFLUSH && queue != TCIOFLUSH) {
            errno = EINVAL; return -1;
        }
        if (queue == TCIFLUSH || queue == TCIOFLUSH) mosaicVTTYDrainInput(fd);
        return 0;
    }
    typedef int (*Native)(int, int);
    Native native = (Native)mosaicVTTYNativeSymbol("tcflush");
    return native != NULL ? native(fd, queue) : (errno = ENOTTY, -1);
}

__attribute__((used, visibility("default")))
int tcflow(int fd, int action) {
    if (mosaicVTTYStateForFD(fd) != NULL) {
        if (action != TCOOFF && action != TCOON && action != TCIOFF && action != TCION) {
            errno = EINVAL; return -1;
        }
        return 0;
    }
    typedef int (*Native)(int, int);
    Native native = (Native)mosaicVTTYNativeSymbol("tcflow");
    return native != NULL ? native(fd, action) : (errno = ENOTTY, -1);
}

__attribute__((used, visibility("default")))
int tcsendbreak(int fd, int duration) {
    if (mosaicVTTYStateForFD(fd) != NULL) { (void)duration; return 0; }
    typedef int (*Native)(int, int);
    Native native = (Native)mosaicVTTYNativeSymbol("tcsendbreak");
    return native != NULL ? native(fd, duration) : (errno = ENOTTY, -1);
}

__attribute__((used, visibility("default")))
pid_t tcgetpgrp(int fd) {
    MosaicVirtualTTYState* state = mosaicVTTYStateForFD(fd);
    if (state != NULL) {
        pthread_mutex_lock(&state->lock);
        pid_t value = state->foregroundPgrp;
        pthread_mutex_unlock(&state->lock);
        return value;
    }
    typedef pid_t (*Native)(int);
    Native native = (Native)mosaicVTTYNativeSymbol("tcgetpgrp");
    return native != NULL ? native(fd) : (errno = ENOTTY, (pid_t)-1);
}

__attribute__((used, visibility("default")))
int tcsetpgrp(int fd, pid_t pgrp) {
    MosaicVirtualTTYState* state = mosaicVTTYStateForFD(fd);
    if (state != NULL) {
        if (pgrp <= 0) { errno = EINVAL; return -1; }
        pthread_mutex_lock(&state->lock);
        state->foregroundPgrp = pgrp;
        pthread_mutex_unlock(&state->lock);
        return 0;
    }
    typedef int (*Native)(int, pid_t);
    Native native = (Native)mosaicVTTYNativeSymbol("tcsetpgrp");
    return native != NULL ? native(fd, pgrp) : (errno = ENOTTY, -1);
}

__attribute__((used, visibility("default")))
pid_t tcgetsid(int fd) {
    if (mosaicVTTYStateForFD(fd) != NULL) return getsid(0);
    typedef pid_t (*Native)(int);
    Native native = (Native)mosaicVTTYNativeSymbol("tcgetsid");
    return native != NULL ? native(fd) : (errno = ENOTTY, (pid_t)-1);
}

static int mosaicVTTYIoctl(int fd, unsigned long request, void* argument) {
    MosaicVirtualTTYState* state = mosaicVTTYStateForFD(fd);
    if (state == NULL) return INT_MIN;
    switch (request) {
        case TIOCGWINSZ:
            if (argument == NULL) { errno = EFAULT; return -1; }
            pthread_mutex_lock(&state->lock);
            *(struct winsize*)argument = state->window;
            pthread_mutex_unlock(&state->lock);
            return 0;
        case TIOCSWINSZ:
            if (argument == NULL) { errno = EFAULT; return -1; }
            pthread_mutex_lock(&state->lock);
            state->window = *(const struct winsize*)argument;
            pthread_mutex_unlock(&state->lock);
            return 0;
        case TIOCGETA:
            return mosaicVTTYCopyAttributes(state, (struct termios*)argument);
        case TIOCSETA:
        case TIOCSETAW:
        case TIOCSETAF:
            if (request == TIOCSETAF) mosaicVTTYDrainInput(fd);
            return mosaicVTTYSetAttributes(state, (const struct termios*)argument);
        case TIOCGPGRP:
            if (argument == NULL) { errno = EFAULT; return -1; }
            *(pid_t*)argument = tcgetpgrp(fd);
            return 0;
        case TIOCSPGRP:
            if (argument == NULL) { errno = EFAULT; return -1; }
            return tcsetpgrp(fd, *(pid_t*)argument);
        default:
            return INT_MIN;
    }
}

__attribute__((used, visibility("default")))
int ioctl(int fd, unsigned long request, ...) {
    va_list arguments;
    va_start(arguments, request);
    void* argument = NULL;
    switch (request) {
        case TIOCGWINSZ: case TIOCSWINSZ:
        case TIOCGETA: case TIOCSETA: case TIOCSETAW: case TIOCSETAF:
        case TIOCGPGRP: case TIOCSPGRP:
        case FIONREAD: case FIONBIO:
            argument = va_arg(arguments, void*);
            break;
        default:
            argument = va_arg(arguments, void*);
            break;
    }
    va_end(arguments);

    int virtualResult = mosaicVTTYIoctl(fd, request, argument);
    if (virtualResult != INT_MIN) return virtualResult;
    typedef int (*Native)(int, unsigned long, ...);
    Native native = (Native)mosaicVTTYNativeSymbol("ioctl");
    return native != NULL ? native(fd, request, argument) : (errno = ENOTTY, -1);
}
