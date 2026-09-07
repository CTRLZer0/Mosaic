#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct MosaicRunnerPTY MosaicRunnerPTY;

// Creates a generation-local virtual TTY around transport descriptors opened
// by the Swift runner control-plane. The function duplicates all descriptors;
// callers retain ownership of outputFD/inputFD/resizeFD.
MosaicRunnerPTY* mosaicRunnerPTYCreateWithTransportFDs(int outputFD,
                                                       int inputFD,
                                                       int resizeFD,
                                                       uint32_t columns,
                                                       uint32_t rows);

// Saves the runner's stdio and attaches fd 0/1/2 to the PTY slave.
int mosaicRunnerPTYAttach(MosaicRunnerPTY* pty);

// Restores runner stdio, drains the master, stops transport pumps and frees pty.
void mosaicRunnerPTYRestoreAndDestroy(MosaicRunnerPTY* pty);

#ifdef __cplusplus
}
#endif
