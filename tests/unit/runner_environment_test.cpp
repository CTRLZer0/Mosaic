/*
 * Mosaic — isolated runner environment tests.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/process/RunnerEnvironment.h>

#include <cstdlib>
#include <iostream>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "runner environment failure: " << message << '\n';
        std::exit(1);
    }
}

}  // namespace

int main() {
    using namespace mosaic::process;

    RunnerSlotPool pool(1);
    RunnerSlotLease lease;
    require(static_cast<bool>(pool.acquire("com.example.Editor", lease)),
            "test acquires an isolated runner lease");

    RunnerEnvironmentConfig config;
    config.lease = lease;
    config.sandboxMode = SandboxMode::Strict;
    config.networkAccess = NetworkAccess::LocalNetwork;
    config.guestBundlePath = "/private/mosaic/slots/0/Guest.app";
    config.dataRoot = "/private/mosaic/slots/0/Data";
    config.cacheRoot = "/private/mosaic/slots/0/Caches";
    config.temporaryRoot = "/private/mosaic/slots/0/Tmp";
    config.runtimeRoot = "/private/mosaic/runtime";
    config.sessionKey = "session-42";

    RunnerEnvironment environment;
    require(static_cast<bool>(buildRunnerEnvironment(config, environment)),
            "strict runner environment builds");
    require(environment["MOSAIC_RUNNER_APP_GROUP"] == lease.appGroupIdentifier,
            "runner receives its lease-specific app group");
    require(environment["MOSAIC_RUNNER_SLOT_GENERATION"] ==
                std::to_string(lease.generation),
            "runner receives its exact lease generation");
    require(environment["MOSAIC_SANDBOX_ENABLED"] == "1" &&
                environment["MOSAIC_SANDBOX_MODE"] == "strict",
            "strict sandbox mode is explicit in the runner contract");
    require(environment["MOSAIC_NETWORK_ACCESS"] == "local",
            "network capability is immutable runner state");
    require(environment["MOSAIC_GUEST_BUNDLE_PATH"] == config.guestBundlePath,
            "guest bundle boundary is precomputed at launch");

    config.guestBundlePath = "/private/mosaic/slots/0/../other/Guest.app";
    require(!static_cast<bool>(buildRunnerEnvironment(config, environment)),
            "unsafe sandbox root is rejected before guest launch");

    config.guestBundlePath = "/private/mosaic/slots/0/Guest.app";
    config.sandboxMode = SandboxMode::Disabled;
    config.networkAccess = NetworkAccess::Internet;
    require(static_cast<bool>(buildRunnerEnvironment(config, environment)) &&
                environment["MOSAIC_SANDBOX_ENABLED"] == "0" &&
                environment["MOSAIC_SANDBOX_MODE"] == "disabled" &&
                environment["MOSAIC_NETWORK_ACCESS"] == "internet",
            "developer opt-out and network policy remain explicit in the runner contract");

    config.sandboxMode = SandboxMode::Audit;
    require(static_cast<bool>(buildRunnerEnvironment(config, environment)) &&
                environment["MOSAIC_SANDBOX_ENABLED"] == "1" &&
                environment["MOSAIC_SANDBOX_MODE"] == "audit",
            "audit mode remains observable without becoming disabled");

    std::cout << "mosaic runner environment tests passed\n";
    return 0;
}
