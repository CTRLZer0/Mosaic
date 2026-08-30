/*
 * Mosaic — runtime provider ABI v1.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: C ABI between the Mosaic core and independently updateable runtime
 *         packages. Packages may wrap Node.js, CPython, Bun or native tools.
 * Changelog:
 * - 2026-08-29: append optional external-command broker to host ABI.
 * - 2026-08-29: let providers publish active invocation context for live stop.
 * - 2026-08-29: ABI v1.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MOSAIC_RUNTIME_PROVIDER_ABI_V1 1u

// Provider packages are linked with hidden visibility to keep their internal
// symbols private. The ABI query is the one deliberate public entry point that
// DynamicRuntimeAdapter resolves with dlsym, so it must remain exported.
#if defined(__GNUC__) || defined(__clang__)
#define MOSAIC_RUNTIME_PROVIDER_EXPORT __attribute__((visibility("default")))
#else
#define MOSAIC_RUNTIME_PROVIDER_EXPORT
#endif

struct MosaicCommandBrokerV1;

typedef enum MosaicProviderStreamV1 {
    MOSAIC_PROVIDER_STDOUT_V1 = 1,
    MOSAIC_PROVIDER_STDERR_V1 = 2,
} MosaicProviderStreamV1;

typedef enum MosaicProviderSignalV1 {
    MOSAIC_PROVIDER_INTERRUPT_V1 = 1,
    MOSAIC_PROVIDER_TERMINATE_V1 = 2,
    MOSAIC_PROVIDER_QUIT_V1 = 3,
    MOSAIC_PROVIDER_HANGUP_V1 = 4,
} MosaicProviderSignalV1;

typedef struct MosaicRuntimeHostV1 {
    uint32_t abi_version;
    void* context;
    size_t (*read_stdin)(void* context, void* buffer, size_t capacity);
    int (*stdin_closed)(void* context);
    int (*write_output)(void* context, MosaicProviderStreamV1 stream,
                        const void* bytes, size_t length);
    size_t (*take_signals)(void* context, MosaicProviderSignalV1* signals, size_t capacity);
    int (*terminal_size)(void* context, uint16_t* columns, uint16_t* rows,
                         uint16_t* pixel_width, uint16_t* pixel_height,
                         uint64_t* generation);
    void (*set_invocation_context)(void* context, void* invocation_context);

    /// Optional tail extension. Providers must NULL-check before use. Older
    /// ABI-v1 providers compiled before this field remain binary compatible
    /// because they only read the original prefix of MosaicRuntimeHostV1.
    const struct MosaicCommandBrokerV1* command_broker;
} MosaicRuntimeHostV1;

typedef struct MosaicRuntimeRequestV1 {
    int argc;
    const char* const* argv;
    const char* cwd;
    const char* const* envp;
    int terminal;
} MosaicRuntimeRequestV1;

typedef struct MosaicRuntimeProviderV1 {
    uint32_t abi_version;
    const char* provider_id;
    const char* runtime_version;
    uint64_t capabilities;

    int (*run)(const MosaicRuntimeRequestV1* request,
               const MosaicRuntimeHostV1* host);

    void (*request_stop)(void* invocation_context);
} MosaicRuntimeProviderV1;

typedef const MosaicRuntimeProviderV1* (*MosaicRuntimeProviderQueryV1)(void);

#ifdef __cplusplus
}
#endif
