/*
 * Mosaic — external command broker.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Stable C/C++ bridge used by embedded POSIX shells and language
 *         runtimes to execute external commands through Mosaic rather than
 *         fork(), vfork(), posix_spawn() or host execve().
 * Changelog: 2026-08-29 — initial synchronous broker contract.
 */
#pragma once

#include <stddef.h>

#ifdef __cplusplus
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <mosaic/process/CommandRuntime.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef enum MosaicBrokerStream {
    MOSAIC_BROKER_STDOUT = 1,
    MOSAIC_BROKER_STDERR = 2,
} MosaicBrokerStream;

typedef int (*MosaicBrokerWriteCallback)(void* context,
                                         MosaicBrokerStream stream,
                                         const void* bytes,
                                         size_t length);

typedef struct MosaicBrokerRequest {
    int argc;
    const char* const* argv;
    const char* const* envp;
    const char* cwd;
    const void* stdin_bytes;
    size_t stdin_length;
    MosaicBrokerWriteCallback write;
    void* write_context;
} MosaicBrokerRequest;

typedef int (*MosaicBrokerRunFunction)(void* context,
                                       const MosaicBrokerRequest* request);

typedef struct MosaicCommandBrokerV1 {
    unsigned abi_version;
    void* context;
    MosaicBrokerRunFunction run;
} MosaicCommandBrokerV1;

#define MOSAIC_COMMAND_BROKER_ABI_V1 1u

#ifdef __cplusplus
}  // extern "C"

namespace mosaic::process {

/// C++ owner for the same ABI. One broker is scoped to a UserlandSession so
/// cwd, environment, PATH, capabilities and generation remain authoritative.
class CommandBroker {
public:
    explicit CommandBroker(CommandRuntime runtime,
                           CommandEnvironment environment);

    CommandResult run(const std::vector<std::string>& arguments,
                      const CommandEnvironment& childEnvironment,
                      std::string_view standardInput) const;

    MosaicCommandBrokerV1 cABI();

private:
    static int runC(void* context, const MosaicBrokerRequest* request);

    CommandRuntime runtime_;
    CommandEnvironment baseEnvironment_;
};

}  // namespace mosaic::process
#endif
