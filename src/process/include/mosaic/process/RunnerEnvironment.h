/*
 * Mosaic — isolated runner launch environment.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: immutable environment contract passed from the host to one AOT runner slot.
 * Changelog:
 * - 2026-08-28: initial generation-bound sandbox/IPC environment builder.
 */
#pragma once

#include <string>
#include <unordered_map>

#include <mosaic/core/Status.h>
#include <mosaic/process/RunnerSlotPool.h>
#include <mosaic/process/SandboxPolicy.h>

namespace mosaic::process {

struct RunnerEnvironmentConfig {
    RunnerSlotLease lease;
    SandboxMode sandboxMode = SandboxMode::Strict;
    std::string guestBundlePath;
    std::string dataRoot;
    std::string cacheRoot;
    std::string temporaryRoot;
    std::string runtimeRoot;
    std::string sessionKey;
};

using RunnerEnvironment = std::unordered_map<std::string, std::string>;

/// Builds the complete per-launch environment before guest code executes.
///
/// The hot runtime never has to discover security state from global defaults:
/// the runner receives one immutable slot identity, generation, app group and
/// sandbox root set. This also gives UIKit/AppKit frame/input channels a single
/// migration point away from `group.dev.mosaic.shared`.
core::Status buildRunnerEnvironment(const RunnerEnvironmentConfig& config,
                                    RunnerEnvironment& out);

}  // namespace mosaic::process
