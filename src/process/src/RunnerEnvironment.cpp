/*
 * Mosaic — isolated runner launch environment.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: validates and materializes generation-bound AOT runner environment state.
 * Changelog:
 * - 2026-08-29: publish immutable MOSAIC_NETWORK_ACCESS capability.
 * - 2026-08-28: initial implementation.
 */
#include <mosaic/process/RunnerEnvironment.h>

#include <charconv>

namespace mosaic::process {

namespace {

bool safeToken(std::string_view value) {
    return !value.empty() && value.find('\0') == std::string_view::npos &&
           value.find('=') == std::string_view::npos;
}

std::string decimal(uint64_t value) {
    char buffer[32];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    return result.ec == std::errc{} ? std::string(buffer, result.ptr) : std::string{};
}

core::Status validateRoot(std::string_view value, std::string_view label) {
    if (!SandboxPolicy::isSafeAbsolutePath(value)) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   std::string(label) + " is not a safe absolute path");
    }
    return core::Status::ok();
}

}  // namespace

core::Status buildRunnerEnvironment(const RunnerEnvironmentConfig& config,
                                    RunnerEnvironment& out) {
    out.clear();
    if (!config.lease.valid()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "runner environment requires a valid slot lease");
    }
    if (!safeToken(config.lease.extensionIdentifier) ||
        !safeToken(config.lease.appGroupIdentifier) ||
        !safeToken(config.sessionKey)) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "runner environment contains an invalid identity token");
    }

    for (const auto& [value, label] : {
             std::pair<std::string_view, std::string_view>{config.guestBundlePath,
                                                          "guest bundle root"},
             {config.dataRoot, "guest data root"},
             {config.cacheRoot, "guest cache root"},
             {config.temporaryRoot, "guest temporary root"},
             {config.runtimeRoot, "Mosaic runtime root"},
         }) {
        const auto status = validateRoot(value, label);
        if (!status) return status;
    }

    const std::string slotIndex = decimal(config.lease.index);
    const std::string generation = decimal(config.lease.generation);
    if (slotIndex.empty() || generation.empty()) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "could not encode runner slot identity");
    }

    out.reserve(14);
    out.emplace("MOSAIC_RUNNER_SLOT_INDEX", slotIndex);
    out.emplace("MOSAIC_RUNNER_SLOT_GENERATION", generation);
    out.emplace("MOSAIC_RUNNER_EXTENSION_ID", config.lease.extensionIdentifier);
    out.emplace("MOSAIC_RUNNER_APP_GROUP", config.lease.appGroupIdentifier);
    out.emplace("MOSAIC_GUEST_BUNDLE_PATH", config.guestBundlePath);
    out.emplace("MOSAIC_SANDBOX_DATA_ROOT", config.dataRoot);
    out.emplace("MOSAIC_SANDBOX_CACHE_ROOT", config.cacheRoot);
    out.emplace("MOSAIC_SANDBOX_TEMP_ROOT", config.temporaryRoot);
    out.emplace("MOSAIC_SANDBOX_RUNTIME_ROOT", config.runtimeRoot);
    out.emplace("MOSAIC_GUEST_FRAME_KEY", config.sessionKey);
    out.emplace("MOSAIC_SANDBOX_ENABLED",
                config.sandboxMode == SandboxMode::Disabled ? "0" : "1");
    out.emplace("MOSAIC_SANDBOX_MODE",
                config.sandboxMode == SandboxMode::Strict ? "strict" :
                config.sandboxMode == SandboxMode::Compatible ? "compatible" :
                config.sandboxMode == SandboxMode::Audit ? "audit" : "disabled");
    out.emplace("MOSAIC_NETWORK_ACCESS", networkAccessName(config.networkAccess));
    return core::Status::ok();
}

}  // namespace mosaic::process
