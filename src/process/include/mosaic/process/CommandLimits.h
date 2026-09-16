#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MOSAIC_COMMAND_MAX_VECTOR_ENTRIES 4096u
#define MOSAIC_COMMAND_MAX_ENTRY_BYTES (1024u * 1024u)
#define MOSAIC_COMMAND_MAX_TEXT_BYTES (16u * 1024u * 1024u)
#define MOSAIC_COMMAND_MAX_CWD_BYTES 4095u
#define MOSAIC_COMMAND_MAX_STDIN_BYTES (16u * 1024u * 1024u)

#ifdef __cplusplus
}
#endif
