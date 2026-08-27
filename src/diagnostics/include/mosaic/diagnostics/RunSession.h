/*
 * Mosaic — persistent launch sessions and diagnostic logs.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: append-only run journal shared by frontends and execution backends.
 * Changelog:
 * - 2026-08-27: make concurrent session writes safe.
 */
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <mutex>
#include <vector>

#include <mosaic/core/Status.h>

namespace mosaic::diagnostics {

enum class RunOutcome {
    Running,
    Succeeded,
    Failed,
    Crashed,
    Terminated,
};

struct RunSession {
    std::string id;
    uint64_t startedAtUnixMillis = 0;
    std::string applicationIdentifier;
    std::string executableHash;
    std::string mosaicVersion;
    std::string hostPlatform;
    std::string runtimeConfiguration;
    std::string provider;
    std::string compatibilityProfile;
    std::string executionPlan;
};

/// Persists one immutable directory per launch. Metadata is written once and
/// events are appended; a later launch can never truncate a previous run log.
class RunSessionStore {
public:
    explicit RunSessionStore(std::string directory);

    core::Status begin(RunSession session, std::string& sessionID);
    core::Status append(std::string_view sessionID, std::string_view stream,
                        std::string_view line);
    core::Status finish(std::string_view sessionID, RunOutcome outcome, int exitCode);
    core::Status exportMarkdown(std::string_view sessionID, std::string& output) const;

    std::vector<RunSession> list() const;
    const std::string& directory() const { return directory_; }

private:
    std::string metadataPath(std::string_view sessionID) const;
    std::string eventsPath(std::string_view sessionID) const;
    std::string directory_;
    mutable std::mutex mutex_;
};

const char* runOutcomeName(RunOutcome outcome);

}  // namespace mosaic::diagnostics
