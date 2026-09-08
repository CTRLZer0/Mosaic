/*
 * Mosaic — guarded large guest stack.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#ifndef MOSAIC_AOT_GUEST_STACK_H
#define MOSAIC_AOT_GUEST_STACK_H

#include <stddef.h>
#include <stdint.h>
#include <mach-o/loader.h>

#if defined(__cplusplus)
extern "C" {
#endif

/* Default and effective usable bytes reserved for the guest entry stack.
 * LC_MAIN.stacksize is treated as a minimum request, with a defensive cap. */
size_t mosaicGuestLargeStackBytes(void);
size_t mosaicGuestEffectiveStackBytes(uint64_t requestedStackSize);

/* Installs a ~1 MB alternate signal stack (idempotent). */
void mosaicGuestInstallAltstack(void);

/* sigaction with SA_ONSTACK so handlers survive guest stack overflows. */
int mosaicGuestSigactionOnstack(int signalNumber, void (*handler)(int),
                                void** previousHandler);
int mosaicGuestSigactionRestore(int signalNumber, void* previousHandler);

/* Runs the guest main on a dedicated 64 MB guarded stack. */
int mosaicGuestRunOnLargeStack(int (*guestMain)(int, char**, char**, char**),
                               int argc, char** argv, char** envp, char** apple);
int mosaicGuestRunOnLargeStackSized(int (*guestMain)(int, char**, char**, char**),
                                    int argc, char** argv, char** envp, char** apple,
                                    uint64_t requestedStackSize);
int mosaicGuestRunOnLargeStackPrepared(
    int (*guestMain)(int, char**, char**, char**), int argc, char** argv,
    char** envp, char** apple, uint64_t requestedStackSize);

/* Installs the guest Darwin process globals before dyld loads the executable,
 * so image initializers/constructors observe the same argv/envp/progname that
 * LC_MAIN will receive. The returned token is nestable and must be popped. */
void* mosaicGuestPushProcessGlobals(int argc, char** argv, char** envp);
void mosaicGuestPopProcessGlobals(void* token);

/* Resolves LC_MAIN through the shared Darwin ABI validator. Returns the
 * MosaicDarwinEntryStatus numeric value and optionally writes entry/offset. */
int mosaicGuestResolveLCMain(const struct mach_header* imageHeader, intptr_t slide,
                             void** entryOut, uint64_t* entryOffsetOut,
                             uint64_t* stackSizeOut);

/* Accepts dlsym("main") only when dyld reports that the symbol is owned by
 * the loaded guest image itself, never by one of its dependencies. */
void* mosaicGuestOwnedMain(void* handle, const struct mach_header* imageHeader);
const char* mosaicGuestLCMainStatusName(int status);

/* Opt-in address-space diagnostics (MOSAIC_ADDRESS_SPACE_DIAGNOSTICS=1). */
void mosaicGuestLogAddressSpaceLimit(void);

/* Installs an SA_SIGINFO logger that records the exact faulting PC and then
 * chains into `chainHandler` for the backtrace/exit path. */
void mosaicGuestInstallFaultInfoLogger(void (*chainHandler)(int), int logFD);

/* StikJIT universal-protocol jitcalls. These must only be invoked while the
 * target process is attached to a compatible JIT debug session. */
void* mosaicGuestJIT26PrepareRegion(void* address, size_t length);
void mosaicGuestJIT26Detach(void);

/* Returns non-zero once a debugger is tracing the runner process. */
int mosaicGuestDebuggerAttached(void);

/* Test-only W^X probe used by the device automation. Writes a two-instruction
 * ARM64 function into anonymous memory, asks StikJIT to bless the region,
 * changes the mapping from RW to RX and invokes it. Returns 42 on success.
 * stage: 1=mmap/write, 2=mprotect RX, 3=TXM prepare, 4=execution. */
int mosaicGuestProbeDynamicCode(int* stage, int* systemError);

/* External-relay probe: asks debugserver to allocate the RX page by passing
 * x0=NULL through the universal prepare-region jitcall. The Mac relay fills
 * this test page while the process is stopped, then returns its address. */
int mosaicGuestProbeDebuggerAllocatedCode(int* stage, int* systemError);

#if defined(__cplusplus)
}
#endif

#endif /* MOSAIC_AOT_GUEST_STACK_H */
