/*
 * Mosaic — in-process CLI exit guard.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: keeps libc exit/_exit inside a packaged command from terminating
 *         the Mosaic host process. dyld interpose records in the main image
 *         do not reliably rewrite imports of later dlopen'd provider dylibs
 *         on iOS, so this also rebinds GOT slots in every non-system image.
 * Changelog:
 * - 2026-08-30: keep the run symbol live, restore host stdio, catch fatal signals.
 * - 2026-08-30: rebind GOT/lazy pointers in dlopen'd command images.
 * - 2026-08-30: intercept exit/_exit/_Exit while a provider invocation is armed.
 */

#include "MosaicEmbeddedExit.h"

#include <mosaic/process/CommandRuntimeC.h>

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <mach-o/nlist.h>
#include <mach/mach.h>
#include <mach/vm_map.h>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

// macOS exposes several non-portable spawn file-actions that the iOS SDK
// deliberately marks unavailable. MosaicSys implements compatible broker-backed
// entry points under internal names so the guest import rebind can target them
// without asking the iOS compiler/linker to reference unavailable SDK symbols.
extern int mosaic_spawn_file_actions_addchdir_np(posix_spawn_file_actions_t* actions,
                                                  const char* path);
extern int mosaic_spawn_file_actions_addfchdir_np(posix_spawn_file_actions_t* actions,
                                                   int fd);
extern int mosaic_spawn_file_actions_addinherit_np(posix_spawn_file_actions_t* actions,
                                                    int fd);

#if defined(__has_feature) && __has_feature(ptrauth_calls)
#include <ptrauth.h>
#define MOSAIC_PTRAUTH 1
#else
#define MOSAIC_PTRAUTH 0
#endif

typedef void (*MosaicLibcExit)(int);

typedef struct MosaicEmbeddedExitFrame {
    sigjmp_buf jump;
    int status;
    int armed;
    struct MosaicEmbeddedExitFrame* previous;
} MosaicEmbeddedExitFrame;

static _Thread_local MosaicEmbeddedExitFrame* mosaicEmbeddedExitTop;
static MosaicLibcExit mosaicRealExit;
static MosaicLibcExit mosaicRealUnderlineExit;
static MosaicLibcExit mosaicRealUnderlineExitCap;
static void (*mosaicRealAbort)(void);
static int mosaicRebindRegistered;
static int mosaicAtexitRegistered;
static atomic_int mosaicArmedInvocations;

struct dyld_interpose_tuple {
    const void* replacement;
    const void* original;
};

extern void dyld_dynamic_interpose(const struct mach_header* mh,
                                   const struct dyld_interpose_tuple array[],
                                   size_t count) __attribute__((weak_import));

static void mosaicCatchProcessExit(int status);
static void mosaicCatchUnderlineExit(int status);
static void mosaicCatchAbort(void);
static void mosaicRebindLoadedImages(void);

static MosaicLibcExit mosaicResolveExit(const char* symbol) {
    // Prefer libSystem's export. RTLD_NEXT from the main image can return our
    // own interposer, which would make GOT matching and dyld_dynamic_interpose
    // fail for every later dlopen'd command.
    void* libc = dlopen("/usr/lib/libSystem.B.dylib", RTLD_LAZY | RTLD_NOLOAD);
    if (libc != NULL) {
        MosaicLibcExit resolved = (MosaicLibcExit)dlsym(libc, symbol);
        if (resolved != NULL &&
            resolved != mosaicCatchProcessExit &&
            resolved != mosaicCatchUnderlineExit) {
            return resolved;
        }
    }
    MosaicLibcExit resolved = (MosaicLibcExit)dlsym(RTLD_NEXT, symbol);
    if (resolved == mosaicCatchProcessExit || resolved == mosaicCatchUnderlineExit) {
        return NULL;
    }
    return resolved;
}

static void mosaicTerminateProcess(int status) __attribute__((noreturn));
static void mosaicTerminateProcess(int status) {
    (void)status;
    __builtin_trap();
}

static void mosaicCallRealExit(MosaicLibcExit fallback, int status) __attribute__((noreturn));
static void mosaicCallRealExit(MosaicLibcExit fallback, int status) {
    if (fallback != NULL &&
        fallback != mosaicCatchProcessExit &&
        fallback != mosaicCatchUnderlineExit) {
        fallback(status);
    }
    mosaicTerminateProcess(status);
}

static void mosaicRefuseHostTermination(void) __attribute__((noreturn));
static void mosaicRefuseHostTermination(void) {
    const char message[] =
        "[MosaicCommandFault] blocked process termination while a command is isolated\n";
    (void)write(STDERR_FILENO, message, sizeof(message) - 1);
    pthread_exit(NULL);
    for (;;) pause();
}

static void mosaicCatchArmedOrDie(MosaicLibcExit fallback, int status)
    __attribute__((noreturn));
static void mosaicCatchArmedOrDie(MosaicLibcExit fallback, int status) {
    MosaicEmbeddedExitFrame* frame = mosaicEmbeddedExitTop;
    if (frame != NULL && frame->armed) {
        frame->status = status;
        frame->armed = 0;
        fflush(NULL);
        siglongjmp(frame->jump, 1);
    }
    if (atomic_load(&mosaicArmedInvocations) > 0) {
        mosaicRefuseHostTermination();
    }
    mosaicCallRealExit(fallback, status);
}

static void mosaicCatchProcessExit(int status) {
    mosaic_embedded_exit_install();
    mosaicCatchArmedOrDie(mosaicRealExit, status);
}

static void mosaicCatchUnderlineExit(int status) {
    mosaic_embedded_exit_install();
    mosaicCatchArmedOrDie(mosaicRealUnderlineExit != NULL ? mosaicRealUnderlineExit
                                                          : mosaicRealUnderlineExitCap,
                          status);
}

static void mosaicCatchAbort(void) {
    mosaic_embedded_exit_install();
    MosaicEmbeddedExitFrame* frame = mosaicEmbeddedExitTop;
    if (frame != NULL && frame->armed) {
        frame->status = 128 + SIGABRT;
        frame->armed = 0;
        siglongjmp(frame->jump, 1);
    }
    if (atomic_load(&mosaicArmedInvocations) > 0) {
        mosaicRefuseHostTermination();
    }
    if (mosaicRealAbort != NULL) mosaicRealAbort();
    mosaicTerminateProcess(128 + SIGABRT);
}

static void* mosaicFnToPtr(MosaicLibcExit fn) {
    return (void*)(uintptr_t)fn;
}

static void* mosaicStripPointer(void* pointer) {
#if MOSAIC_PTRAUTH
    return ptrauth_strip(pointer, ptrauth_key_function_pointer);
#else
    return pointer;
#endif
}

static void* mosaicSignPointer(void* pointer, void** slot) {
#if MOSAIC_PTRAUTH
    return ptrauth_sign_unauthenticated(mosaicStripPointer(pointer),
                                        ptrauth_key_function_pointer, slot);
#else
    (void)slot;
    return pointer;
#endif
}

static int mosaicIsSystemImage(const char* name) {
    if (name == NULL || name[0] == '\0') return 1;
    if (strstr(name, "/usr/lib/") != NULL) return 1;
    if (strstr(name, "/System/") != NULL) return 1;
    if (strstr(name, "/Developer/") != NULL) return 1;
    return 0;
}

static int mosaicPointerIsExit(void* pointer, MosaicLibcExit* originalOut) {
    void* stripped = mosaicStripPointer(pointer);
    if (stripped == NULL) return 0;
    if (stripped == mosaicFnToPtr(mosaicCatchProcessExit) ||
        stripped == mosaicFnToPtr(mosaicCatchUnderlineExit) ||
        stripped == mosaicFnToPtr((MosaicLibcExit)(uintptr_t)mosaicCatchAbort)) {
        return 0;
    }
    if (mosaicRealExit != NULL && stripped == mosaicStripPointer(mosaicFnToPtr(mosaicRealExit))) {
        if (originalOut != NULL) *originalOut = mosaicRealExit;
        return 1;
    }
    if (mosaicRealUnderlineExit != NULL &&
        stripped == mosaicStripPointer(mosaicFnToPtr(mosaicRealUnderlineExit))) {
        if (originalOut != NULL) *originalOut = mosaicRealUnderlineExit;
        return 2;
    }
    if (mosaicRealUnderlineExitCap != NULL &&
        stripped == mosaicStripPointer(mosaicFnToPtr(mosaicRealUnderlineExitCap))) {
        if (originalOut != NULL) *originalOut = mosaicRealUnderlineExitCap;
        return 2;
    }
    if (mosaicRealAbort != NULL &&
        stripped == mosaicStripPointer((void*)(uintptr_t)mosaicRealAbort)) {
        return 3;
    }
    return 0;
}

static int mosaicMakeWritable(void* address, size_t size) {
    if (address == NULL || size == 0) return 0;
    long configured = sysconf(_SC_PAGESIZE);
    const uintptr_t pageSize = configured > 0 ? (uintptr_t)configured : 16384u;
    const uintptr_t start = (uintptr_t)address & ~(pageSize - 1);
    const uintptr_t end = ((uintptr_t)address + size + pageSize - 1) & ~(pageSize - 1);
    const size_t length = (size_t)(end - start);
    if (mprotect((void*)start, length, PROT_READ | PROT_WRITE) == 0) return 1;
    const int mprotectErrno = errno;
    kern_return_t kr = vm_protect(mach_task_self(), start, (vm_size_t)length, FALSE,
                                  VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY);
    if (kr == KERN_SUCCESS) return 1;
    kr = vm_protect(mach_task_self(), start, (vm_size_t)length, FALSE,
                    VM_PROT_READ | VM_PROT_WRITE);
    if (kr == KERN_SUCCESS) return 1;
    if (getenv("MOSAIC_EXIT_DEBUG") != NULL) {
        fprintf(stderr,
                "[MosaicCommandFault] makeWritable ptr=%p len=%zu mprotect_errno=%d vm_kr=%d\n",
                (void*)start, length, mprotectErrno, kr);
    }
    return 0;
}

static int mosaicSectionIsBindTable(const struct section_64* section) {
    const uint32_t type = section->flags & SECTION_TYPE;
    if (type == S_LAZY_SYMBOL_POINTERS || type == S_NON_LAZY_SYMBOL_POINTERS) return 1;
    static const char* names[] = {
        "__got", "__auth_got", "__auth_ptr", "__la_symbol_ptr", "__nl_symbol_ptr",
        "__la_objc_ptr", NULL
    };
    for (size_t index = 0; names[index] != NULL; ++index) {
        if (strncmp(section->sectname, names[index], 16) == 0) return 1;
    }
    if (strncmp(section->sectname, "__got", 5) == 0) return 1;
    return 0;
}

static void mosaicRebindSlot(void** slot, int kind) {
    void* replacement = mosaicFnToPtr(mosaicCatchProcessExit);
    if (kind == 2) replacement = mosaicFnToPtr(mosaicCatchUnderlineExit);
    else if (kind == 3) replacement = (void*)(uintptr_t)mosaicCatchAbort;
    if (!mosaicMakeWritable(slot, sizeof(*slot))) return;
    *slot = mosaicSignPointer(replacement, slot);
}

static void mosaicRebindRawSlot(void** slot, void* replacement) {
    if (slot == NULL || replacement == NULL) return;
    if (!mosaicMakeWritable(slot, sizeof(*slot))) return;
    *slot = mosaicSignPointer(replacement, slot);
}

static void* mosaicProcessReplacement(const char* name) {
    if (name == NULL) return NULL;
    if (strcmp(name, "_posix_spawn") == 0) return (void*)(uintptr_t)&posix_spawn;
    if (strcmp(name, "_posix_spawnp") == 0) return (void*)(uintptr_t)&posix_spawnp;
    if (strcmp(name, "_posix_spawn_file_actions_init") == 0)
        return (void*)(uintptr_t)&posix_spawn_file_actions_init;
    if (strcmp(name, "_posix_spawn_file_actions_destroy") == 0)
        return (void*)(uintptr_t)&posix_spawn_file_actions_destroy;
    if (strcmp(name, "_posix_spawn_file_actions_addclose") == 0)
        return (void*)(uintptr_t)&posix_spawn_file_actions_addclose;
    if (strcmp(name, "_posix_spawn_file_actions_adddup2") == 0)
        return (void*)(uintptr_t)&posix_spawn_file_actions_adddup2;
    if (strcmp(name, "_posix_spawn_file_actions_addopen") == 0)
        return (void*)(uintptr_t)&posix_spawn_file_actions_addopen;
    if (strcmp(name, "_posix_spawn_file_actions_addchdir_np") == 0)
        return (void*)(uintptr_t)&mosaic_spawn_file_actions_addchdir_np;
    if (strcmp(name, "_posix_spawn_file_actions_addfchdir_np") == 0)
        return (void*)(uintptr_t)&mosaic_spawn_file_actions_addfchdir_np;
    if (strcmp(name, "_posix_spawn_file_actions_addinherit_np") == 0)
        return (void*)(uintptr_t)&mosaic_spawn_file_actions_addinherit_np;
    if (strcmp(name, "_waitpid") == 0) return (void*)(uintptr_t)&waitpid;
    if (strcmp(name, "_wait") == 0) return (void*)(uintptr_t)&wait;
    if (strcmp(name, "_wait4") == 0) return (void*)(uintptr_t)&wait4;
    if (strcmp(name, "_system") == 0) return (void*)(uintptr_t)&mosaic_command_system;
    if (strcmp(name, "_popen") == 0) return (void*)(uintptr_t)&mosaic_command_popen;
    if (strcmp(name, "_pclose") == 0) return (void*)(uintptr_t)&mosaic_command_pclose;
    return NULL;
}

static void mosaicRebindBindTable(const struct section_64* section, intptr_t slide) {
    if (section->size < sizeof(void*)) return;
    void** slots = (void**)((uintptr_t)slide + section->addr);
    const size_t count = section->size / sizeof(void*);
    if (!mosaicMakeWritable(slots, section->size)) return;
    for (size_t index = 0; index < count; ++index) {
        MosaicLibcExit original = NULL;
        const int kind = mosaicPointerIsExit(slots[index], &original);
        if (kind != 0) mosaicRebindSlot(&slots[index], kind);
    }
}

static void mosaicRebindIndirectSymbols(const struct mach_header_64* header, intptr_t slide) {
    const uint8_t* cursor = (const uint8_t*)header + sizeof(*header);
    const struct segment_command_64* linkedit = NULL;
    const struct symtab_command* symtab = NULL;
    const struct dysymtab_command* dysymtab = NULL;
    for (uint32_t index = 0; index < header->ncmds; ++index) {
        const struct load_command* command = (const struct load_command*)cursor;
        if (command->cmd == LC_SEGMENT_64) {
            const struct segment_command_64* segment = (const struct segment_command_64*)cursor;
            if (strncmp(segment->segname, SEG_LINKEDIT, 16) == 0) linkedit = segment;
        } else if (command->cmd == LC_SYMTAB) {
            symtab = (const struct symtab_command*)cursor;
        } else if (command->cmd == LC_DYSYMTAB) {
            dysymtab = (const struct dysymtab_command*)cursor;
        }
        cursor += command->cmdsize;
    }
    if (linkedit == NULL || symtab == NULL || dysymtab == NULL ||
        dysymtab->nindirectsyms == 0) {
        return;
    }

    const uintptr_t linkeditBase =
        (uintptr_t)slide + linkedit->vmaddr - linkedit->fileoff;
    const struct nlist_64* symbols =
        (const struct nlist_64*)(linkeditBase + symtab->symoff);
    const char* strings = (const char*)(linkeditBase + symtab->stroff);
    const uint32_t* indirect = (const uint32_t*)(linkeditBase + dysymtab->indirectsymoff);

    cursor = (const uint8_t*)header + sizeof(*header);
    for (uint32_t index = 0; index < header->ncmds; ++index) {
        const struct load_command* command = (const struct load_command*)cursor;
        if (command->cmd == LC_SEGMENT_64) {
            const struct segment_command_64* segment = (const struct segment_command_64*)cursor;
            const struct section_64* sections = (const struct section_64*)(segment + 1);
            for (uint32_t sectionIndex = 0; sectionIndex < segment->nsects; ++sectionIndex) {
                const struct section_64* section = &sections[sectionIndex];
                const uint32_t type = section->flags & SECTION_TYPE;
                if (type != S_LAZY_SYMBOL_POINTERS && type != S_NON_LAZY_SYMBOL_POINTERS) {
                    continue;
                }
                void** slots = (void**)((uintptr_t)slide + section->addr);
                const uint32_t* indices = indirect + section->reserved1;
                const size_t count = section->size / sizeof(void*);
                if (!mosaicMakeWritable(slots, section->size)) continue;
                for (size_t slot = 0; slot < count; ++slot) {
                    const uint32_t symbolIndex = indices[slot];
                    if (symbolIndex == INDIRECT_SYMBOL_ABS ||
                        symbolIndex == INDIRECT_SYMBOL_LOCAL ||
                        symbolIndex == (INDIRECT_SYMBOL_LOCAL | INDIRECT_SYMBOL_ABS) ||
                        symbolIndex >= symtab->nsyms) {
                        continue;
                    }
                    const uint32_t stringOffset = symbols[symbolIndex].n_un.n_strx;
                    if (stringOffset == 0 || stringOffset >= symtab->strsize) continue;
                    const char* name = strings + stringOffset;
                    if (name[0] != '_') continue;
                    if (strcmp(name, "_exit") == 0) mosaicRebindSlot(&slots[slot], 1);
                    else if (strcmp(name, "__exit") == 0 || strcmp(name, "__Exit") == 0) {
                        mosaicRebindSlot(&slots[slot], 2);
                    } else if (strcmp(name, "_abort") == 0) {
                        mosaicRebindSlot(&slots[slot], 3);
                    } else {
                        void* processReplacement = mosaicProcessReplacement(name);
                        if (processReplacement == NULL) continue;
                        mosaicRebindRawSlot(&slots[slot], processReplacement);
                    }
                    if (getenv("MOSAIC_EXIT_DEBUG") != NULL) {
                        fprintf(stderr, "[MosaicCommandFault] rebound %s slot=%p\n",
                                name, (void*)&slots[slot]);
                    }
                }
            }
        }
        cursor += command->cmdsize;
    }
}

static void mosaicAtexitGuard(void) {
    MosaicEmbeddedExitFrame* frame = mosaicEmbeddedExitTop;
    if (frame == NULL || !frame->armed) {
        if (atomic_load(&mosaicArmedInvocations) > 0) mosaicRefuseHostTermination();
        return;
    }
    frame->status = frame->status != 0 ? frame->status : 1;
    frame->armed = 0;
    fflush(NULL);
    siglongjmp(frame->jump, 1);
}

static void mosaicRebindImage(const struct mach_header* rawHeader, intptr_t slide) {
    if (rawHeader == NULL || rawHeader->magic != MH_MAGIC_64) return;
    // The main executable already has __DATA,__interpose. Rewriting its GOT
    // at process start SIGBUS-es on pages dyld left read-only.
    if (rawHeader->filetype == MH_EXECUTE) return;
    const char* name = NULL;
    Dl_info info;
    if (dladdr(rawHeader, &info) != 0) name = info.dli_fname;
    if (mosaicIsSystemImage(name)) return;

    if (getenv("MOSAIC_EXIT_DEBUG") != NULL) {
        fprintf(stderr, "[MosaicCommandFault] rebind image=%s interpose=%p real_exit=%p\n",
                name != NULL ? name : "?",
                (void*)(uintptr_t)dyld_dynamic_interpose,
                mosaicFnToPtr(mosaicRealExit));
    }

    const struct mach_header_64* header = (const struct mach_header_64*)rawHeader;
    const uint8_t* cursor = (const uint8_t*)header + sizeof(*header);
    for (uint32_t index = 0; index < header->ncmds; ++index) {
        const struct load_command* command = (const struct load_command*)cursor;
        if (command->cmd == LC_SEGMENT_64) {
            const struct segment_command_64* segment = (const struct segment_command_64*)cursor;
            if (strncmp(segment->segname, "__DATA_CONST", 16) == 0 ||
                strncmp(segment->segname, "__AUTH_CONST", 16) == 0 ||
                strncmp(segment->segname, "__DATA", 16) == 0 ||
                strncmp(segment->segname, "__AUTH", 16) == 0) {
                (void)mosaicMakeWritable((void*)((uintptr_t)slide + segment->vmaddr),
                                         (size_t)segment->vmsize);
            }
        }
        cursor += command->cmdsize;
    }

    if (dyld_dynamic_interpose != NULL && mosaicRealExit != NULL) {
        struct dyld_interpose_tuple tuples[4];
        size_t count = 0;
        tuples[count].replacement = mosaicFnToPtr(mosaicCatchProcessExit);
        tuples[count].original = mosaicFnToPtr(mosaicRealExit);
        count += 1;
        if (mosaicRealUnderlineExit != NULL) {
            tuples[count].replacement = mosaicFnToPtr(mosaicCatchUnderlineExit);
            tuples[count].original = mosaicFnToPtr(mosaicRealUnderlineExit);
            count += 1;
        }
        if (mosaicRealUnderlineExitCap != NULL) {
            tuples[count].replacement = mosaicFnToPtr(mosaicCatchUnderlineExit);
            tuples[count].original = mosaicFnToPtr(mosaicRealUnderlineExitCap);
            count += 1;
        }
        if (mosaicRealAbort != NULL) {
            tuples[count].replacement = (void*)(uintptr_t)mosaicCatchAbort;
            tuples[count].original = (void*)(uintptr_t)mosaicRealAbort;
            count += 1;
        }
        dyld_dynamic_interpose(rawHeader, tuples, count);
    }

    mosaicRebindIndirectSymbols(header, slide);

    cursor = (const uint8_t*)header + sizeof(*header);
    for (uint32_t index = 0; index < header->ncmds; ++index) {
        const struct load_command* command = (const struct load_command*)cursor;
        if (command->cmd == LC_SEGMENT_64) {
            const struct segment_command_64* segment = (const struct segment_command_64*)cursor;
            if (strncmp(segment->segname, "__DATA", 16) != 0 &&
                strncmp(segment->segname, "__DATA_CONST", 16) != 0 &&
                strncmp(segment->segname, "__AUTH", 16) != 0 &&
                strncmp(segment->segname, "__AUTH_CONST", 16) != 0) {
                cursor += command->cmdsize;
                continue;
            }
            const struct section_64* sections = (const struct section_64*)(segment + 1);
            for (uint32_t sectionIndex = 0; sectionIndex < segment->nsects; ++sectionIndex) {
                if (mosaicSectionIsBindTable(&sections[sectionIndex])) {
                    mosaicRebindBindTable(&sections[sectionIndex], slide);
                }
            }
        }
        cursor += command->cmdsize;
    }
}

static void mosaicRebindLoadedImages(void) {
    const uint32_t count = _dyld_image_count();
    for (uint32_t index = 0; index < count; ++index) {
        mosaicRebindImage(_dyld_get_image_header(index),
                          _dyld_get_image_vmaddr_slide(index));
    }
}

static void mosaicRestoreStdio(int saved[3]) {
    for (int fd = 0; fd < 3; ++fd) {
        if (saved[fd] >= 0) {
            (void)dup2(saved[fd], fd);
            (void)close(saved[fd]);
            saved[fd] = -1;
        }
    }
}

static void mosaicWriteFault(const char* reason, int status) {
    char line[192];
    const int length = snprintf(line, sizeof(line),
                                "[MosaicCommandFault] %s status=%d\n",
                                reason != NULL ? reason : "command aborted", status);
    if (length > 0) {
        (void)write(STDERR_FILENO, line, (size_t)length);
        const char* path = getenv("MOSAIC_COMMAND_FAULT_LOG");
        if (path != NULL && path[0] != '\0') {
            int flags = O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC;
#ifdef O_NOFOLLOW
            flags |= O_NOFOLLOW;
#endif
            const int logFD = open(path, flags, 0600);
            if (logFD >= 0) {
                struct stat attributes = {0};
                if (fstat(logFD, &attributes) == 0 && S_ISREG(attributes.st_mode) &&
                    attributes.st_nlink == 1) {
                    (void)write(logFD, line, (size_t)length);
                }
                (void)close(logFD);
            }
        }
    }
}

static bool mosaicSynchronousFaultSignal(int signo) {
    return signo == SIGSEGV || signo == SIGBUS || signo == SIGILL ||
           signo == SIGFPE || signo == SIGTRAP || signo == SIGSYS;
}

static void mosaicCrashSignal(int signo, siginfo_t* info, void* context) {
    (void)context;
    MosaicEmbeddedExitFrame* frame = mosaicEmbeddedExitTop;
    if (frame != NULL && frame->armed) {
        frame->status = 128 + signo;
        frame->armed = 0;
        const char message[] = "[MosaicCommandFault] isolated command received a fatal signal\n";
        (void)write(STDERR_FILENO, message, sizeof(message) - 1);
        siglongjmp(frame->jump, 1);
    }
    if (atomic_load(&mosaicArmedInvocations) > 0) {
        mosaicRefuseHostTermination();
    }

    struct sigaction fallback;
    memset(&fallback, 0, sizeof(fallback));
    fallback.sa_handler = SIG_DFL;
    sigemptyset(&fallback.sa_mask);
    (void)sigaction(signo, &fallback, NULL);

    // For synchronous hardware faults, returning retries the exact faulting
    // instruction with the default disposition. CrashReporter then records the
    // original PC/thread instead of a synthetic raise() from this handler.
    if (mosaicSynchronousFaultSignal(signo) && info != NULL && info->si_code > 0) return;
    raise(signo);
}

static char mosaicAltStackMemory[128 * 1024];

static void mosaicInstallIsolatedSignalsOnce(void) {
    static int installed = 0;
    if (installed) return;
    installed = 1;
    stack_t alt;
    memset(&alt, 0, sizeof(alt));
    alt.ss_sp = mosaicAltStackMemory;
    alt.ss_size = sizeof(mosaicAltStackMemory);
    (void)sigaltstack(&alt, NULL);
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_sigaction = mosaicCrashSignal;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_ONSTACK | SA_NODEFER | SA_SIGINFO;
    static const int signals[] = {
        SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGTRAP, SIGSYS
    };
    for (size_t index = 0; index < sizeof(signals) / sizeof(signals[0]); ++index) {
        (void)sigaction(signals[index], &action, NULL);
    }
}

__attribute__((used, visibility("default")))
void mosaic_embedded_exit_install(void) {
    if (mosaicRealExit == NULL) mosaicRealExit = mosaicResolveExit("exit");
    if (mosaicRealUnderlineExit == NULL) {
        mosaicRealUnderlineExit = mosaicResolveExit("_exit");
    }
    if (mosaicRealUnderlineExitCap == NULL) {
        mosaicRealUnderlineExitCap = mosaicResolveExit("_Exit");
    }
    if (!mosaicAtexitRegistered) {
        mosaicAtexitRegistered = 1;
        atexit(mosaicAtexitGuard);
    }
    if (!mosaicRebindRegistered) {
        mosaicRebindRegistered = 1;
        _dyld_register_func_for_add_image(mosaicRebindImage);
    } else {
        mosaicRebindLoadedImages();
    }
    if (mosaicRealAbort == NULL) {
        void* libc = dlopen("/usr/lib/libSystem.B.dylib", RTLD_LAZY | RTLD_NOLOAD);
        if (libc != NULL) {
            mosaicRealAbort = (void (*)(void))dlsym(libc, "abort");
            if (mosaicRealAbort == mosaicCatchAbort) mosaicRealAbort = NULL;
        }
    }
    mosaicInstallIsolatedSignalsOnce();
    (void)&mosaic_embedded_exit_run;
}

__attribute__((used, visibility("default")))
int mosaic_embedded_exit_run(int (*fn)(void* context), void* context) {
    if (fn == NULL) return 126;
    mosaic_embedded_exit_install();

    int savedStdio[3] = {
        dup(STDIN_FILENO), dup(STDOUT_FILENO), dup(STDERR_FILENO)
    };
    MosaicEmbeddedExitFrame frame = {0};
    frame.previous = mosaicEmbeddedExitTop;
    mosaicEmbeddedExitTop = &frame;
    atomic_fetch_add(&mosaicArmedInvocations, 1);
    if (sigsetjmp(frame.jump, 1) != 0) {
        const int status = frame.status != 0 ? frame.status : 1;
        mosaicEmbeddedExitTop = frame.previous;
        atomic_fetch_sub(&mosaicArmedInvocations, 1);
        mosaicRestoreStdio(savedStdio);
        mosaicWriteFault("command terminated the process", status);
        return status;
    }

    frame.armed = 1;
    mosaicRebindLoadedImages();
    const int result = fn(context);
    frame.armed = 0;
    mosaicEmbeddedExitTop = frame.previous;
    atomic_fetch_sub(&mosaicArmedInvocations, 1);
    mosaicRestoreStdio(savedStdio);
    return result;
}

#define MOSAIC_DYLD_INTERPOSE(replacement, replacee)                           \
    __attribute__((used)) static struct {                                      \
        const void* replacement;                                               \
        const void* replacee;                                                  \
    } mosaic_interpose_##replacee                                              \
        __attribute__((section("__DATA,__interpose"))) = {                     \
            (const void*)(unsigned long)&replacement,                          \
            (const void*)(unsigned long)&replacee                              \
        }

MOSAIC_DYLD_INTERPOSE(mosaicCatchProcessExit, exit);
MOSAIC_DYLD_INTERPOSE(mosaicCatchUnderlineExit, _exit);
MOSAIC_DYLD_INTERPOSE(mosaicCatchUnderlineExit, _Exit);
MOSAIC_DYLD_INTERPOSE(mosaicCatchAbort, abort);

__attribute__((constructor))
static void mosaicEmbeddedExitConstructor(void) {
    mosaic_embedded_exit_install();
}
