/*
 * Mosaic — guarded large guest stack.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * The AOT guest runs on the runner extension main thread, but on the stack
 * that the extension process inherited — far smaller than what desktop
 * Chromium expects for its browser main thread. ChatGPT/Electron faulted
 * SIGSEGV with the stack pointer deep below the usable range roughly two
 * seconds after the entry point. This module gives the guest entry point a
 * dedicated, explicitly reserved stack with guard pages and installs an
 * alternate signal stack so an eventual overflow is still logged by the
 * persistent crash handler instead of dying without diagnostics.
 */
#include "MosaicAOTGuestStack.h"

#include <dlfcn.h>
#include <errno.h>
#include <libkern/OSCacheControl.h>
#include <mach/mach.h>
#include <pthread.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/proc.h>
#include <sys/sysctl.h>
#include <sys/ucontext.h>
#include <unistd.h>

#define MOSAIC_GUEST_STACK_USABLE_BYTES ((size_t)64 << 20)
#define MOSAIC_GUEST_STACK_GUARD_PAGES 2

#if defined(__aarch64__)
__attribute__((noinline, optnone, naked))
void* mosaicGuestJIT26PrepareRegion(void* address, size_t length) {
    __asm__ volatile(
        "mov x16, #1\n"
        "brk #0xf00d\n"
        "ret\n"
    );
}

__attribute__((noinline, optnone, naked))
void mosaicGuestJIT26Detach(void) {
    __asm__ volatile(
        "mov x16, #0\n"
        "brk #0xf00d\n"
        "ret\n"
    );
}
#else
void* mosaicGuestJIT26PrepareRegion(void* address, size_t length) {
    (void)length;
    return address;
}

void mosaicGuestJIT26Detach(void) {}
#endif

int mosaicGuestDebuggerAttached(void) {
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, getpid()};
    struct kinfo_proc info;
    size_t size = sizeof(info);
    memset(&info, 0, sizeof(info));
    if (sysctl(mib, 4, &info, &size, NULL, 0) != 0 || size < sizeof(info)) {
        return 0;
    }
    return (info.kp_proc.p_flag & P_TRACED) != 0;
}

int mosaicGuestProbeDynamicCode(int* stage, int* systemError) {
    if (stage != NULL) *stage = 1;
    if (systemError != NULL) *systemError = 0;
#if !defined(__aarch64__)
    if (systemError != NULL) *systemError = ENOTSUP;
    return -1;
#else
    const long rawPageSize = sysconf(_SC_PAGESIZE);
    const size_t pageSize = rawPageSize > 0 ? (size_t)rawPageSize : 16384U;
    void* code = mmap(NULL, pageSize, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANON, -1, 0);
    if (code == MAP_FAILED) {
        if (systemError != NULL) *systemError = errno;
        return -1;
    }

    /* The TXM prepare packet writes 0x69 to the first byte of each page.
     * Keep that byte semantically stable in this probe: mov w9,#43 starts
     * with 0x69, followed by the actual mov w0,#42 and ret. A production
     * JIT allocator uses a writable alias after preparing its RX mapping. */
    const uint32_t instructions[] = {0x52800569U, 0x52800540U, 0xd65f03c0U};
    memcpy(code, instructions, sizeof(instructions));
    sys_icache_invalidate(code, sizeof(instructions));

    if (stage != NULL) *stage = 2;
    if (mprotect(code, pageSize, PROT_READ | PROT_EXEC) != 0) {
        if (systemError != NULL) *systemError = errno;
        (void)munmap(code, pageSize);
        return -1;
    }

    if (stage != NULL) *stage = 3;
    if (mosaicGuestJIT26PrepareRegion(code, pageSize) != code) {
        if (systemError != NULL) *systemError = EACCES;
        (void)munmap(code, pageSize);
        return -1;
    }
    sys_icache_invalidate(code, sizeof(instructions));

    if (stage != NULL) *stage = 4;
    int (*function)(void) = (int (*)(void))code;
    const int result = function();
    (void)munmap(code, pageSize);
    return result;
#endif
}

int mosaicGuestProbeDebuggerAllocatedCode(int* stage, int* systemError) {
    if (stage != NULL) *stage = 1;
    if (systemError != NULL) *systemError = 0;
#if !defined(__aarch64__)
    if (systemError != NULL) *systemError = ENOTSUP;
    return -1;
#else
    const long rawPageSize = sysconf(_SC_PAGESIZE);
    const size_t pageSize = rawPageSize > 0 ? (size_t)rawPageSize : 16384U;
    if (stage != NULL) *stage = 2;
    void* code = mosaicGuestJIT26PrepareRegion(NULL, pageSize);
    if (code == NULL) {
        if (systemError != NULL) *systemError = EACCES;
        return -1;
    }
    if (stage != NULL) *stage = 3;
    sys_icache_invalidate(code, 12U);
    if (stage != NULL) *stage = 4;
    int (*function)(void) = (int (*)(void))code;
    return function();
#endif
}

size_t mosaicGuestLargeStackBytes(void) {
    return MOSAIC_GUEST_STACK_USABLE_BYTES;
}

static void mosaicGuestInstallAltstackOnce(void) {
    const long rawPageSize = sysconf(_SC_PAGESIZE);
    const size_t pageSize = rawPageSize > 0 ? (size_t)rawPageSize : 4096U;
    const size_t size = pageSize * 256U;  /* ~1 MB alternate signal stack */
    void* memory = mmap(NULL, size, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANON, -1, 0);
    if (memory == MAP_FAILED) {
        return;
    }
    stack_t stack;
    memset(&stack, 0, sizeof(stack));
    stack.ss_sp = memory;
    stack.ss_size = size;
    stack.ss_flags = 0;
    (void)sigaltstack(&stack, NULL);
}

void mosaicGuestInstallAltstack(void) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, mosaicGuestInstallAltstackOnce);
}

int mosaicGuestSigactionOnstack(int signalNumber, void (*handler)(int),
                                void** previousHandler) {
    struct sigaction action;
    struct sigaction previous;
    memset(&action, 0, sizeof(action));
    action.sa_handler = handler;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_ONSTACK | SA_RESTART;
    if (sigaction(signalNumber, &action, &previous) != 0) {
        return -1;
    }
    if (previousHandler != NULL) {
        *previousHandler = (void*)previous.sa_handler;
    }
    return 0;
}

int mosaicGuestSigactionRestore(int signalNumber, void* previousHandler) {
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = previousHandler != NULL
        ? (void (*)(int))previousHandler
        : SIG_DFL;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESTART;
    return sigaction(signalNumber, &action, NULL);
}

#if defined(__aarch64__)
/* Use the function ABI directly. Extended-asm operands can alias x19 (the
 * saved host SP), both for newStack and the result, and the compiler cannot
 * model an embedded call's register clobbers. A naked trampoline has no
 * compiler-generated prologue/epilogue or operand register allocation. */
__attribute__((noinline, naked))
static int mosaicGuestEnter(void* stackTop,
                            int (*guestMain)(int, char**, char**),
                            int argc, char** argv, char** envp) {
    __asm__ volatile(
        "stp x29, x30, [sp, #-32]!\n"
        "stp x19, x20, [sp, #16]\n"
        "mov x29, sp\n"
        "mov x19, sp\n"
        "mov x9, x1\n"
        "mov sp, x0\n"
        "mov w0, w2\n"
        "mov x1, x3\n"
        "mov x2, x4\n"
        "blr x9\n"
        "mov sp, x19\n"
        "ldp x19, x20, [sp, #16]\n"
        "ldp x29, x30, [sp], #32\n"
        "ret\n"
    );
}
#elif defined(__x86_64__)
__attribute__((noinline))
static int mosaicGuestEnter(void* stackTop,
                            int (*guestMain)(int, char**, char**),
                            int argc, char** argv, char** envp) {
    int result;
    __asm__ volatile(
        "pushq %%rbp\n"
        "pushq %%rbx\n"
        "pushq %%r12\n"
        "pushq %%r13\n"
        "pushq %%r14\n"
        "pushq %%r15\n"
        "movq %%rsp, %%rbx\n"
        "movq %[newStack], %%rsp\n"
        "movl %k[argc], %%edi\n"
        "movq %[argv], %%rsi\n"
        "movq %[envp], %%rdx\n"
        "call *%[guestMain]\n"
        "movl %%eax, %k[out]\n"
        "movq %%rbx, %%rsp\n"
        "popq %%r15\n"
        "popq %%r14\n"
        "popq %%r13\n"
        "popq %%r12\n"
        "popq %%rbx\n"
        "popq %%rbp\n"
        : [out] "=r"(result)
        : [newStack] "r"(stackTop),
          [guestMain] "r"(guestMain),
          [argc] "r"(argc),
          [argv] "r"(argv),
          [envp] "r"(envp)
        : "rax", "rcx", "rdx", "rdi", "rsi", "r8", "r9", "r10", "r11",
          "memory"
    );
    return result;
}
#else
static int mosaicGuestEnter(void* stackTop,
                            int (*guestMain)(int, char**, char**),
                            int argc, char** argv, char** envp) {
    (void)stackTop;
    return guestMain(argc, argv, envp);
}
#endif

int mosaicGuestRunOnLargeStack(int (*guestMain)(int, char**, char**),
                               int argc, char** argv, char** envp) {
    const long rawPageSize = sysconf(_SC_PAGESIZE);
    if (guestMain == NULL || rawPageSize <= 0) {
        return guestMain != NULL ? guestMain(argc, argv, envp) : -1;
    }
    const size_t pageSize = (size_t)rawPageSize;
    const size_t mappingSize =
        MOSAIC_GUEST_STACK_USABLE_BYTES + pageSize * MOSAIC_GUEST_STACK_GUARD_PAGES;
    void* mapping = mmap(NULL, mappingSize, PROT_NONE,
                         MAP_PRIVATE | MAP_ANON, -1, 0);
    if (mapping == MAP_FAILED) {
        return guestMain(argc, argv, envp);
    }
    char* base = (char*)mapping;
    if (mprotect(base + pageSize, MOSAIC_GUEST_STACK_USABLE_BYTES,
                 PROT_READ | PROT_WRITE) != 0) {
        munmap(mapping, mappingSize);
        return guestMain(argc, argv, envp);
    }
    uintptr_t top = (uintptr_t)base + pageSize + MOSAIC_GUEST_STACK_USABLE_BYTES;
    top &= ~(uintptr_t)15U;
    const int result = mosaicGuestEnter((void*)top, guestMain, argc, argv, envp);
    /* Guests that exit() never reach this point; teardown is best effort. */
    munmap(mapping, mappingSize);
    return result;
}

void mosaicGuestLogAddressSpaceLimit(void) {
    const mach_port_t task = mach_task_self();
    vm_address_t cursor = (vm_address_t)1 << 32;
    vm_address_t top = 0;
    for (;;) {
        vm_address_t regionAddress = cursor;
        vm_size_t regionSize = 0;
        vm_region_submap_info_data_64_t regionInfo;
        mach_msg_type_number_t regionInfoCount = VM_REGION_SUBMAP_INFO_COUNT_64;
        natural_t nestingDepth = 0;
        const kern_return_t status = vm_region_recurse_64(
            task,
            &regionAddress,
            &regionSize,
            &nestingDepth,
            (vm_region_recurse_info_t)&regionInfo,
            &regionInfoCount
        );
        if (status != KERN_SUCCESS) {
            break;
        }
        cursor = regionAddress + regionSize;
        if (cursor <= regionAddress) {
            break;
        }
        top = cursor;
    }
    void* probe = mmap(NULL, (size_t)32 << 30, PROT_NONE,
                       MAP_PRIVATE | MAP_ANON, -1, 0);
    char message[160];
    const int count = snprintf(
        message, sizeof(message),
        "[MosaicRunner] address space top=0x%llx probe32g=%s\n",
        (unsigned long long)top,
        probe == MAP_FAILED ? "failed" : "ok"
    );
    if (count > 0) {
        (void)write(STDERR_FILENO, message,
                    (size_t)(count < (int)sizeof(message) ? count
                                                          : (int)sizeof(message)));
    }
    if (probe != MAP_FAILED) {
        (void)munmap(probe, (size_t)32 << 30);
    }
}

static void (*mosaicFaultChain)(int) = NULL;

static void mosaicFaultInfoHandler(int signalNumber, siginfo_t* info,
                                   void* context) {
    uintptr_t pc = 0;
#if defined(__aarch64__)
    pc = (uintptr_t)((ucontext_t*)context)->uc_mcontext->__ss.__pc;
#elif defined(__x86_64__)
    pc = (uintptr_t)((ucontext_t*)context)->uc_mcontext->__ss.__rip;
#endif
    Dl_info symbolInfo;
    memset(&symbolInfo, 0, sizeof(symbolInfo));
    char line[512];
    int count;
    if (dladdr((const void*)pc, &symbolInfo) != 0) {
        const uintptr_t base = (uintptr_t)symbolInfo.dli_fbase;
        const uintptr_t nearest = (uintptr_t)symbolInfo.dli_saddr;
        count = snprintf(
            line, sizeof(line),
            "[MosaicRunner] guest fault signal=%d pc=0x%llx addr=%p image=%s base=0x%llx offset=0x%llx nearest=%s+%llu\n",
            signalNumber,
            (unsigned long long)pc,
            info != NULL ? info->si_addr : NULL,
            symbolInfo.dli_fname != NULL ? symbolInfo.dli_fname : "?",
            (unsigned long long)base,
            (unsigned long long)(pc >= base ? pc - base : 0),
            symbolInfo.dli_sname != NULL ? symbolInfo.dli_sname : "?",
            (unsigned long long)(nearest != 0 && pc >= nearest ? pc - nearest : 0)
        );
    } else {
        count = snprintf(
            line, sizeof(line),
            "[MosaicRunner] guest fault signal=%d pc=0x%llx addr=%p image=unknown\n",
            signalNumber,
            (unsigned long long)pc,
            info != NULL ? info->si_addr : NULL
        );
    }
    if (count > 0) {
        (void)write(STDERR_FILENO, line,
                    (size_t)(count < (int)sizeof(line) ? count
                                                       : (int)sizeof(line)));
    }
    if (mosaicFaultChain != NULL) {
        mosaicFaultChain(signalNumber);
    }
    struct sigaction defaultAction;
    memset(&defaultAction, 0, sizeof(defaultAction));
    defaultAction.sa_handler = SIG_DFL;
    sigemptyset(&defaultAction.sa_mask);
    (void)sigaction(signalNumber, &defaultAction, NULL);
    raise(signalNumber);
}

void mosaicGuestInstallFaultInfoLogger(void (*chainHandler)(int)) {
    static const int signals[] = {
        SIGSEGV, SIGBUS, SIGABRT, SIGILL, SIGFPE, SIGTRAP
    };
    mosaicFaultChain = chainHandler;
    for (size_t index = 0; index < sizeof(signals) / sizeof(signals[0]);
         ++index) {
        struct sigaction action;
        memset(&action, 0, sizeof(action));
        action.sa_sigaction = mosaicFaultInfoHandler;
        action.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESTART;
        sigemptyset(&action.sa_mask);
        (void)sigaction(signals[index], &action, NULL);
    }
}
