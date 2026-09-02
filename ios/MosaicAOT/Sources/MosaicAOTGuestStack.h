/*
 * Mosaic — guarded large guest stack.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#ifndef MOSAIC_AOT_GUEST_STACK_H
#define MOSAIC_AOT_GUEST_STACK_H

#include <stddef.h>

#if defined(__cplusplus)
extern "C" {
#endif

/* Usable bytes reserved for the guest entry point stack. */
size_t mosaicGuestLargeStackBytes(void);

/* Installs a ~1 MB alternate signal stack (idempotent). */
void mosaicGuestInstallAltstack(void);

/* sigaction with SA_ONSTACK so handlers survive guest stack overflows. */
int mosaicGuestSigactionOnstack(int signalNumber, void (*handler)(int),
                                void** previousHandler);
int mosaicGuestSigactionRestore(int signalNumber, void* previousHandler);

/* Runs the guest main on a dedicated 64 MB guarded stack. */
int mosaicGuestRunOnLargeStack(int (*guestMain)(int, char**, char**),
                               int argc, char** argv, char** envp);

/* Logs the process address-space top and probes a 32 GiB reservation. */
void mosaicGuestLogAddressSpaceLimit(void);

/* Installs an SA_SIGINFO logger that records the exact faulting PC and then
 * chains into `chainHandler` for the backtrace/exit path. */
void mosaicGuestInstallFaultInfoLogger(void (*chainHandler)(int));

#if defined(__cplusplus)
}
#endif

#endif /* MOSAIC_AOT_GUEST_STACK_H */
