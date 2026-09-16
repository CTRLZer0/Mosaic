/*
 * Mosaic — POSIX spawn compatibility layer.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Provides asynchronous virtual posix_spawn[p] + waitpid semantics for
 *         embedded runtimes/toolchains whose children execute through the
 *         generation-bound MosaicCommandBroker instead of host fork/exec.
 * Changelog: 2026-08-29 — initial broker-backed spawn implementation.
 */

#include <mosaic/process/CommandBroker.h>
#include <mosaic/process/CommandLimits.h>
#include <mosaic/process/CommandRuntimeC.h>

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <spawn.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

#define MOSAIC_SPAWN_ACTION_MAGIC 0x4d535041u /* MSPA */
#define MOSAIC_SPAWN_MAX_ACTIONS 128u

typedef enum MosaicSpawnActionKind {
    MOSAIC_SPAWN_ACTION_CLOSE = 1,
    MOSAIC_SPAWN_ACTION_DUP2 = 2,
    MOSAIC_SPAWN_ACTION_OPEN = 3,
    MOSAIC_SPAWN_ACTION_CHDIR = 4,
    MOSAIC_SPAWN_ACTION_FCHDIR = 5,
    MOSAIC_SPAWN_ACTION_INHERIT = 6,
} MosaicSpawnActionKind;

typedef struct MosaicSpawnAction {
    MosaicSpawnActionKind kind;
    int fd;
    int target;
    int flags;
    mode_t mode;
    char* path;
} MosaicSpawnAction;

typedef struct MosaicSpawnActions {
    uint32_t magic;
    size_t count;
    MosaicSpawnAction actions[MOSAIC_SPAWN_MAX_ACTIONS];
} MosaicSpawnActions;

typedef struct MosaicVirtualChild {
    pid_t pid;
    const MosaicCommandBrokerV1* broker;
    char** argv;
    int argc;
    char** envp;
    char* cwd;
    int stdinFD;
    int stdoutFD;
    int stderrFD;
    pthread_t thread;
    int exitCode;
    int finished;
    int joined;
    struct MosaicVirtualChild* next;
} MosaicVirtualChild;

static pthread_mutex_t mosaicSpawnLock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t mosaicSpawnCondition = PTHREAD_COND_INITIALIZER;
static MosaicVirtualChild* mosaicChildren = NULL;
static _Atomic int mosaicNextVirtualPID = 0x40000000;

typedef int (*NativeSpawnFunction)(pid_t*, const char*, const posix_spawn_file_actions_t*,
                                   const posix_spawnattr_t*, char* const[], char* const[]);

typedef int (*NativeActionsInit)(posix_spawn_file_actions_t*);
typedef int (*NativeActionsDestroy)(posix_spawn_file_actions_t*);
typedef int (*NativeActionsAddClose)(posix_spawn_file_actions_t*, int);
typedef int (*NativeActionsAddDup2)(posix_spawn_file_actions_t*, int, int);
typedef int (*NativeActionsAddOpen)(posix_spawn_file_actions_t*, int, const char*, int, mode_t);

static void* mosaicNativeSymbol(const char* name) {
    return dlsym(RTLD_NEXT, name);
}

static void mosaicSpawnTrace(const char* phase, const char* subject, int status) {
    fprintf(stderr, "[MosaicSpawn] phase=%s subject=%s status=%d broker=%s\n",
            phase != NULL ? phase : "?", subject != NULL ? subject : "-", status,
            mosaic_command_broker_current() != NULL ? "active" : "none");
}

static char* mosaicDuplicateBoundedString(const char* value, size_t maximumBytes,
                                          size_t* remainingBudget) {
    if (value == NULL) {
        errno = EINVAL;
        return NULL;
    }
    size_t limit = maximumBytes;
    if (remainingBudget != NULL && *remainingBudget < limit)
        limit = *remainingBudget;
    if (limit == 0) {
        errno = E2BIG;
        return NULL;
    }
    const size_t length = strnlen(value, limit + 1u);
    if (length > limit) {
        errno = E2BIG;
        return NULL;
    }
    char* copy = malloc(length + 1u);
    if (copy == NULL) {
        errno = ENOMEM;
        return NULL;
    }
    memcpy(copy, value, length);
    copy[length] = '\0';
    if (remainingBudget != NULL)
        *remainingBudget -= length;
    return copy;
}

static MosaicSpawnActions* mosaicActions(const posix_spawn_file_actions_t* actions) {
    if (actions == NULL || *actions == NULL)
        return NULL;
    MosaicSpawnActions* state = (MosaicSpawnActions*)(*actions);
    return state->magic == MOSAIC_SPAWN_ACTION_MAGIC ? state : NULL;
}

static int mosaicAddAction(posix_spawn_file_actions_t* actions, MosaicSpawnAction action) {
    MosaicSpawnActions* state = mosaicActions(actions);
    if (state == NULL)
        return EINVAL;
    if (state->count >= MOSAIC_SPAWN_MAX_ACTIONS) return ENOMEM;
    state->actions[state->count++] = action;
    return 0;
}

__attribute__((used, visibility("default")))
int posix_spawn_file_actions_init(posix_spawn_file_actions_t* actions) {
    if (actions == NULL) return EINVAL;
    if (mosaic_command_broker_current() == NULL) {
        NativeActionsInit native = (NativeActionsInit)mosaicNativeSymbol("posix_spawn_file_actions_init");
        const int result = native != NULL ? native(actions) : ENOSYS;
        mosaicSpawnTrace("actions-init-native", NULL, result);
        return result;
    }
    MosaicSpawnActions* state = calloc(1, sizeof(*state));
    if (state == NULL) return ENOMEM;
    state->magic = MOSAIC_SPAWN_ACTION_MAGIC;
    *actions = (posix_spawn_file_actions_t)state;
    mosaicSpawnTrace("actions-init-virtual", NULL, 0);
    return 0;
}

__attribute__((used, visibility("default")))
int posix_spawn_file_actions_destroy(posix_spawn_file_actions_t* actions) {
    if (actions == NULL) return EINVAL;
    MosaicSpawnActions* state = mosaicActions(actions);
    if (state == NULL) {
        NativeActionsDestroy native = (NativeActionsDestroy)mosaicNativeSymbol("posix_spawn_file_actions_destroy");
        return native != NULL ? native(actions) : EINVAL;
    }
    for (size_t index = 0; index < state->count; ++index) free(state->actions[index].path);
    state->magic = 0;
    free(state);
    *actions = NULL;
    return 0;
}

__attribute__((used, visibility("default")))
int posix_spawn_file_actions_addclose(posix_spawn_file_actions_t* actions, int fd) {
    MosaicSpawnActions* state = mosaicActions(actions);
    if (state == NULL) {
        NativeActionsAddClose native = (NativeActionsAddClose)mosaicNativeSymbol("posix_spawn_file_actions_addclose");
        return native != NULL ? native(actions, fd) : EINVAL;
    }
    MosaicSpawnAction action = {MOSAIC_SPAWN_ACTION_CLOSE, fd, -1, 0, 0, NULL};
    return mosaicAddAction(actions, action);
}

__attribute__((used, visibility("default"))) int
posix_spawn_file_actions_adddup2(posix_spawn_file_actions_t* actions, int fd, int newfd) {
    MosaicSpawnActions* state = mosaicActions(actions);
    if (state == NULL) {
        NativeActionsAddDup2 native =
            (NativeActionsAddDup2)mosaicNativeSymbol("posix_spawn_file_actions_adddup2");
        return native != NULL ? native(actions, fd, newfd) : EINVAL;
    }
    MosaicSpawnAction action = {MOSAIC_SPAWN_ACTION_DUP2, fd, newfd, 0, 0, NULL};
    return mosaicAddAction(actions, action);
}

__attribute__((used, visibility("default"))) int
posix_spawn_file_actions_addopen(posix_spawn_file_actions_t* actions, int fd, const char* path,
                                 int oflag, mode_t mode) {
    MosaicSpawnActions* state = mosaicActions(actions);
    if (state == NULL) {
        NativeActionsAddOpen native =
            (NativeActionsAddOpen)mosaicNativeSymbol("posix_spawn_file_actions_addopen");
        return native != NULL ? native(actions, fd, path, oflag, mode) : EINVAL;
    }
    if (path == NULL)
        return EINVAL;
    char* copy = mosaicDuplicateBoundedString(path, MOSAIC_COMMAND_MAX_CWD_BYTES, NULL);
    if (copy == NULL)
        return errno == E2BIG ? E2BIG : ENOMEM;
    MosaicSpawnAction action = {MOSAIC_SPAWN_ACTION_OPEN, fd, -1, oflag, mode, copy};
    const int result = mosaicAddAction(actions, action);
    if (result != 0)
        free(copy);
    return result;
}

static int mosaicSpawnAddChdir(posix_spawn_file_actions_t* actions, const char* path) {
    MosaicSpawnActions* state = mosaicActions(actions);
    if (state == NULL || path == NULL) {
        mosaicSpawnTrace("addchdir-rejected", path, ENOTSUP);
        return ENOTSUP;
    }
    char* copy = mosaicDuplicateBoundedString(path, MOSAIC_COMMAND_MAX_CWD_BYTES, NULL);
    if (copy == NULL)
        return errno == E2BIG ? E2BIG : ENOMEM;
    MosaicSpawnAction action = {MOSAIC_SPAWN_ACTION_CHDIR, -1, -1, 0, 0, copy};
    const int result = mosaicAddAction(actions, action);
    if (result != 0)
        free(copy);
    mosaicSpawnTrace("addchdir", path, result);
    return result;
}

__attribute__((used, visibility("default"))) int
posix_spawn_file_actions_addchdir_np(posix_spawn_file_actions_t* actions, const char* path) {
    return mosaicSpawnAddChdir(actions, path);
}

__attribute__((used, visibility("default"))) int
mosaic_spawn_file_actions_addchdir_np(posix_spawn_file_actions_t* actions, const char* path) {
    return mosaicSpawnAddChdir(actions, path);
}

static int mosaicSpawnAddFchdir(posix_spawn_file_actions_t* actions, int fd) {
    if (mosaicActions(actions) == NULL)
        return ENOTSUP;
    MosaicSpawnAction action = {MOSAIC_SPAWN_ACTION_FCHDIR, fd, -1, 0, 0, NULL};
    return mosaicAddAction(actions, action);
}

__attribute__((used, visibility("default"))) int
posix_spawn_file_actions_addfchdir_np(posix_spawn_file_actions_t* actions, int fd) {
    return mosaicSpawnAddFchdir(actions, fd);
}

__attribute__((used, visibility("default"))) int
mosaic_spawn_file_actions_addfchdir_np(posix_spawn_file_actions_t* actions, int fd) {
    return mosaicSpawnAddFchdir(actions, fd);
}

static int mosaicSpawnAddInherit(posix_spawn_file_actions_t* actions, int fd) {
    if (mosaicActions(actions) == NULL)
        return ENOTSUP;
    MosaicSpawnAction action = {MOSAIC_SPAWN_ACTION_INHERIT, fd, -1, 0, 0, NULL};
    return mosaicAddAction(actions, action);
}

__attribute__((used, visibility("default"))) int
posix_spawn_file_actions_addinherit_np(posix_spawn_file_actions_t* actions, int fd) {
    return mosaicSpawnAddInherit(actions, fd);
}

__attribute__((used, visibility("default"))) int
mosaic_spawn_file_actions_addinherit_np(posix_spawn_file_actions_t* actions, int fd) {
    return mosaicSpawnAddInherit(actions, fd);
}

static void mosaicFreeVector(char** values) {
    if (values == NULL)
        return;
    for (size_t index = 0; values[index] != NULL; ++index)
        free(values[index]);
    free(values);
}

static char** mosaicCopyVector(char* const source[], size_t* textBudget, int* countOut) {
    if (countOut != NULL)
        *countOut = 0;
    if (source == NULL || textBudget == NULL) {
        errno = EINVAL;
        return NULL;
    }
    size_t count = 0;
    while (count < MOSAIC_COMMAND_MAX_VECTOR_ENTRIES && source[count] != NULL)
        ++count;
    // Do not dereference source[MOSAIC_COMMAND_MAX_VECTOR_ENTRIES]. Saturation is rejected.
    if (count == MOSAIC_COMMAND_MAX_VECTOR_ENTRIES) {
        errno = E2BIG;
        return NULL;
    }
    char** copy = calloc(count + 1u, sizeof(char*));
    if (copy == NULL) {
        errno = ENOMEM;
        return NULL;
    }
    for (size_t index = 0; index < count; ++index) {
        copy[index] =
            mosaicDuplicateBoundedString(source[index], MOSAIC_COMMAND_MAX_ENTRY_BYTES, textBudget);
        if (copy[index] == NULL) {
            mosaicFreeVector(copy);
            return NULL;
        }
    }
    if (countOut != NULL)
        *countOut = (int)count;
    return copy;
}

static int mosaicReplaceFD(int* slot, int source) {
    if (slot == NULL)
        return EINVAL;
    if (source < 0) {
        if (*slot >= 0)
            close(*slot);
        *slot = -1;
        return 0;
    }
    // dup2(fd, fd) is a no-op. Closing first would turn the source into EBADF.
    if (*slot == source)
        return 0;
    const int replacement = dup(source);
    if (replacement < 0)
        return errno;
    if (*slot >= 0)
        close(*slot);
    *slot = replacement;
    return 0;
}

static int mosaicSourceFD(int source, const int mapped[3]) {
    if (source >= 0 && source <= 2)
        return mapped[source];
    return source;
}

static int mosaicApplyActions(const MosaicSpawnActions* actions, int mapped[3], char** cwdOut) {
    if (actions == NULL)
        return 0;
    for (size_t index = 0; index < actions->count; ++index) {
        const MosaicSpawnAction* action = &actions->actions[index];
        if (action->kind == MOSAIC_SPAWN_ACTION_CLOSE) {
            if (action->fd >= 0 && action->fd <= 2) {
                if (mapped[action->fd] >= 0)
                    close(mapped[action->fd]);
                mapped[action->fd] = -1;
            }
        } else if (action->kind == MOSAIC_SPAWN_ACTION_DUP2) {
            if (action->target >= 0 && action->target <= 2) {
                const int result =
                    mosaicReplaceFD(&mapped[action->target], mosaicSourceFD(action->fd, mapped));
                if (result != 0)
                    return result;
            }
        } else if (action->kind == MOSAIC_SPAWN_ACTION_OPEN) {
            if (action->fd >= 0 && action->fd <= 2) {
                const int opened = open(action->path, action->flags, action->mode);
                if (opened < 0)
                    return errno;
                const int result = mosaicReplaceFD(&mapped[action->fd], opened);
                close(opened);
                if (result != 0)
                    return result;
            }
        } else if (action->kind == MOSAIC_SPAWN_ACTION_CHDIR) {
            free(*cwdOut);
            *cwdOut =
                mosaicDuplicateBoundedString(action->path, MOSAIC_COMMAND_MAX_CWD_BYTES, NULL);
            if (*cwdOut == NULL)
                return errno == E2BIG ? E2BIG : ENOMEM;
        } else if (action->kind == MOSAIC_SPAWN_ACTION_FCHDIR) {
            char path[4096];
            if (fcntl(action->fd, F_GETPATH, path) != 0)
                return errno;
            free(*cwdOut);
            *cwdOut = mosaicDuplicateBoundedString(path, MOSAIC_COMMAND_MAX_CWD_BYTES, NULL);
            if (*cwdOut == NULL)
                return errno == E2BIG ? E2BIG : ENOMEM;
        }
    }
    return 0;
}

static int mosaicWriteChildOutput(void* opaque, MosaicBrokerStream stream, const void* bytes,
                                  size_t length) {
    MosaicVirtualChild* child = (MosaicVirtualChild*)opaque;
    if (child == NULL || (length != 0 && bytes == NULL))
        return -1;
    const int fd = stream == MOSAIC_BROKER_STDERR ? child->stderrFD : child->stdoutFD;
    if (fd < 0) return 0;
    const unsigned char* cursor = (const unsigned char*)bytes;
    size_t offset = 0;
    while (offset < length) {
        const ssize_t written = write(fd, cursor + offset, length - offset);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) return -1;
        offset += (size_t)written;
    }
    return 0;
}

static void* mosaicVirtualChildMain(void* opaque) {
    MosaicVirtualChild* child = (MosaicVirtualChild*)opaque;
    unsigned char* input = NULL;
    size_t inputLength = 0;
    if (child->stdinFD >= 0) {
        size_t capacity = 16 * 1024;
        input = malloc(capacity);
        while (input != NULL && inputLength < MOSAIC_COMMAND_MAX_STDIN_BYTES) {
            if (capacity == inputLength) {
                size_t next = capacity * 2;
                if (next > MOSAIC_COMMAND_MAX_STDIN_BYTES) next = MOSAIC_COMMAND_MAX_STDIN_BYTES;
                unsigned char* grown = realloc(input, next);
                if (grown == NULL) { free(input); input = NULL; break; }
                input = grown;
                capacity = next;
            }
            const ssize_t count = read(child->stdinFD, input + inputLength, capacity - inputLength);
            if (count < 0 && errno == EINTR) continue;
            if (count <= 0) break;
            inputLength += (size_t)count;
        }
    }

    MosaicBrokerRequest request;
    memset(&request, 0, sizeof(request));
    request.argc = child->argc;
    request.argv = (const char* const*)child->argv;
    request.envp = (const char* const*)child->envp;
    request.cwd = child->cwd;
    request.stdin_bytes = input;
    request.stdin_length = inputLength;
    request.write = mosaicWriteChildOutput;
    request.write_context = child;

    int exitCode = 126;
    if (child->broker != NULL && child->broker->abi_version == MOSAIC_COMMAND_BROKER_ABI_V1 &&
        child->broker->run != NULL) {
        exitCode = child->broker->run(child->broker->context, &request);
    }
    free(input);

    pthread_mutex_lock(&mosaicSpawnLock);
    child->exitCode = exitCode;
    child->finished = 1;
    pthread_cond_broadcast(&mosaicSpawnCondition);
    pthread_mutex_unlock(&mosaicSpawnLock);
    return NULL;
}

static void mosaicFreeChild(MosaicVirtualChild* child) {
    if (child == NULL) return;
    if (child->stdinFD >= 0) close(child->stdinFD);
    if (child->stdoutFD >= 0) close(child->stdoutFD);
    if (child->stderrFD >= 0) close(child->stderrFD);
    mosaicFreeVector(child->argv);
    mosaicFreeVector(child->envp);
    free(child->cwd);
    free(child);
}

static int mosaicVirtualSpawn(pid_t* pid, const char* path,
                              const posix_spawn_file_actions_t* fileActions,
                              const posix_spawnattr_t* attributes,
                              char* const argv[], char* const envp[]) {
    (void)path;
    const MosaicCommandBrokerV1* broker = mosaic_command_broker_current();
    if (broker == NULL) {
        mosaicSpawnTrace("virtual-no-broker", path, ENOSYS);
        return ENOSYS;
    }

    short flags = 0;
    if (attributes != NULL && posix_spawnattr_getflags(attributes, &flags) == 0) {
        short allowed = 0;
#ifdef POSIX_SPAWN_CLOEXEC_DEFAULT
        allowed |= POSIX_SPAWN_CLOEXEC_DEFAULT;
#endif
        if ((flags & ~allowed) != 0) {
            fprintf(stderr,
                    "[MosaicSpawn] phase=unsupported-flags subject=%s status=%d flags=0x%x "
                    "allowed=0x%x\n",
                    path != NULL ? path : "-", ENOTSUP, (unsigned short)flags,
                    (unsigned short)allowed);
            return ENOTSUP;
        }
    }

    const MosaicSpawnActions* actions = NULL;
    if (fileActions != NULL && *fileActions != NULL) {
        actions = mosaicActions(fileActions);
        if (actions == NULL) {
            mosaicSpawnTrace("foreign-file-actions", path, ENOTSUP);
            return ENOTSUP;
        }
    }

    MosaicVirtualChild* child = calloc(1, sizeof(*child));
    if (child == NULL)
        return ENOMEM;
    child->stdinFD = -1;
    child->stdoutFD = dup(STDOUT_FILENO);
    child->stderrFD = dup(STDERR_FILENO);
    child->broker = broker;
    size_t textBudget = MOSAIC_COMMAND_MAX_TEXT_BYTES;
    child->argv = mosaicCopyVector(argv, &textBudget, &child->argc);
    if (child->argv == NULL || child->argc <= 0) {
        const int failure = errno == E2BIG ? E2BIG : ENOMEM;
        mosaicFreeChild(child);
        return failure;
    }
    child->envp = mosaicCopyVector(envp != NULL ? envp : environ, &textBudget, NULL);
    if (child->envp == NULL) {
        const int failure = errno == E2BIG ? E2BIG : ENOMEM;
        mosaicFreeChild(child);
        return failure;
    }
    const char* guestPWD = getenv("PWD");
    child->cwd =
        mosaicDuplicateBoundedString(guestPWD != NULL && guestPWD[0] != '\0' ? guestPWD : "/",
                                     MOSAIC_COMMAND_MAX_CWD_BYTES, &textBudget);
    if (child->stdoutFD < 0 || child->stderrFD < 0 || child->cwd == NULL) {
        const int failure = child->cwd == NULL && errno == E2BIG ? E2BIG : ENOMEM;
        mosaicFreeChild(child);
        return failure;
    }

    int mapped[3] = {-1, child->stdoutFD, child->stderrFD};
    const int actionStatus = mosaicApplyActions(actions, mapped, &child->cwd);
    if (actionStatus != 0) {
        child->stdinFD = mapped[0];
        child->stdoutFD = mapped[1];
        child->stderrFD = mapped[2];
        mosaicSpawnTrace("apply-actions", path, actionStatus);
        mosaicFreeChild(child);
        return actionStatus;
    }
    child->stdinFD = mapped[0];
    child->stdoutFD = mapped[1];
    child->stderrFD = mapped[2];
    child->pid = (pid_t)atomic_fetch_add(&mosaicNextVirtualPID, 1);

    pthread_mutex_lock(&mosaicSpawnLock);
    child->next = mosaicChildren;
    mosaicChildren = child;
    pthread_mutex_unlock(&mosaicSpawnLock);

    const int threadStatus = pthread_create(&child->thread, NULL, mosaicVirtualChildMain, child);
    if (threadStatus != 0) {
        pthread_mutex_lock(&mosaicSpawnLock);
        if (mosaicChildren == child) mosaicChildren = child->next;
        else {
            MosaicVirtualChild* cursor = mosaicChildren;
            while (cursor != NULL && cursor->next != child) cursor = cursor->next;
            if (cursor != NULL) cursor->next = child->next;
        }
        pthread_mutex_unlock(&mosaicSpawnLock);
        mosaicSpawnTrace("pthread-create", path, threadStatus);
        mosaicFreeChild(child);
        return threadStatus;
    }
    if (pid != NULL) *pid = child->pid;
    mosaicSpawnTrace("virtual-spawn", path, 0);
    return 0;
}

__attribute__((used, visibility("default")))
int posix_spawn(pid_t* restrict pid, const char* restrict path,
                const posix_spawn_file_actions_t* fileActions,
                const posix_spawnattr_t* restrict attributes,
                char* const argv[restrict], char* const envp[restrict]) {
    if (mosaic_command_broker_current() != NULL)
        return mosaicVirtualSpawn(pid, path, fileActions, attributes, argv, envp);
    NativeSpawnFunction native = (NativeSpawnFunction)mosaicNativeSymbol("posix_spawn");
    const int result = native != NULL ? native(pid, path, fileActions, attributes, argv, envp) : ENOSYS;
    mosaicSpawnTrace("native-spawn", path, result);
    return result;
}

__attribute__((used, visibility("default")))
int posix_spawnp(pid_t* restrict pid, const char* restrict file,
                 const posix_spawn_file_actions_t* fileActions,
                 const posix_spawnattr_t* restrict attributes,
                 char* const argv[restrict], char* const envp[restrict]) {
    if (mosaic_command_broker_current() != NULL)
        return mosaicVirtualSpawn(pid, file, fileActions, attributes, argv, envp);
    NativeSpawnFunction native = (NativeSpawnFunction)mosaicNativeSymbol("posix_spawnp");
    const int result = native != NULL ? native(pid, file, fileActions, attributes, argv, envp) : ENOSYS;
    mosaicSpawnTrace("native-spawnp", file, result);
    return result;
}

static MosaicVirtualChild* mosaicFindChild(pid_t pid, MosaicVirtualChild*** linkOut) {
    MosaicVirtualChild** link = &mosaicChildren;
    while (*link != NULL) {
        if ((pid > 0 && (*link)->pid == pid) || pid == -1) {
            if (linkOut != NULL) *linkOut = link;
            return *link;
        }
        link = &(*link)->next;
    }
    return NULL;
}

__attribute__((used, visibility("default")))
pid_t waitpid(pid_t pid, int* status, int options) {
    pthread_mutex_lock(&mosaicSpawnLock);
    MosaicVirtualChild** link = NULL;
    MosaicVirtualChild* child = mosaicFindChild(pid, &link);
    if (child == NULL) {
        pthread_mutex_unlock(&mosaicSpawnLock);
        typedef pid_t (*NativeWaitPID)(pid_t, int*, int);
        NativeWaitPID native = (NativeWaitPID)mosaicNativeSymbol("waitpid");
        if (mosaic_command_broker_current() == NULL && native != NULL)
            return native(pid, status, options);
        errno = ECHILD;
        return -1;
    }
    if (!child->finished && (options & WNOHANG) != 0) {
        pthread_mutex_unlock(&mosaicSpawnLock);
        return 0;
    }
    while (!child->finished) pthread_cond_wait(&mosaicSpawnCondition, &mosaicSpawnLock);
    if (link != NULL) *link = child->next;
    pthread_mutex_unlock(&mosaicSpawnLock);

    if (!child->joined) {
        pthread_join(child->thread, NULL);
        child->joined = 1;
    }
    const pid_t resultPID = child->pid;
    if (status != NULL) *status = (child->exitCode & 0xff) << 8;
    mosaicFreeChild(child);
    return resultPID;
}

__attribute__((used, visibility("default")))
pid_t wait(int* status) {
    return waitpid(-1, status, 0);
}

__attribute__((used, visibility("default")))
pid_t wait4(pid_t pid, int* status, int options, struct rusage* usage) {
    if (usage != NULL) memset(usage, 0, sizeof(*usage));
    return waitpid(pid, status, options);
}
