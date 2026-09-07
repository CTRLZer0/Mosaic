/*
 * Mosaic — typed sandbox filesystem capabilities.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: capability vocabulary shared by policy compilation, brokers and audit.
 * Changelog:
 * - 2026-09-07: initial capability-based filesystem authority model.
 */
#pragma once

#include <cstdint>
#include <string>

namespace mosaic::process {

enum class SandboxCapabilityRight : uint32_t {
    None = 0,
    Metadata = 1u << 0,
    Read = 1u << 1,
    Write = 1u << 2,
    Execute = 1u << 3,
    Create = 1u << 4,
    Remove = 1u << 5,
    Rename = 1u << 6,
    Symlink = 1u << 7,
};

using SandboxCapabilityRights = uint32_t;
constexpr SandboxCapabilityRights sandboxRight(SandboxCapabilityRight right) noexcept {
    return static_cast<SandboxCapabilityRights>(right);
}

constexpr SandboxCapabilityRights operator|(SandboxCapabilityRight left,
                                            SandboxCapabilityRight right) noexcept {
    return sandboxRight(left) | sandboxRight(right);
}

constexpr SandboxCapabilityRights operator|(SandboxCapabilityRights left,
                                            SandboxCapabilityRight right) noexcept {
    return left | sandboxRight(right);
}

constexpr bool sandboxHasRight(SandboxCapabilityRights rights,
                               SandboxCapabilityRight right) noexcept {
    return (rights & sandboxRight(right)) != 0;
}

enum class SandboxCapabilityOrigin : uint8_t {
    Unknown = 0,
    ApplicationBundle,
    PrivateData,
    Cache,
    Temporary,
    SystemRuntime,
    MosaicRuntime,
    UserGrant,
    Workspace,
    Compatibility,
};
enum class SandboxCapabilityLifetime : uint8_t {
    Launch = 0,
    Session,
    Persistent,
};

struct SandboxCapability {
    std::string root;
    SandboxCapabilityRights rights = 0;
    SandboxCapabilityOrigin origin = SandboxCapabilityOrigin::Unknown;
    SandboxCapabilityLifetime lifetime = SandboxCapabilityLifetime::Launch;
};

enum class SandboxDecisionDisposition : uint8_t {
    DeniedUnconfigured = 0,
    DeniedUnsafePath,
    DeniedNoCapability,
    AllowedCapability,
    AllowedAuditBypass,
    AllowedDisabledBypass,
};

struct SandboxDecision {
    bool policyAllowed = false;
    bool effectiveAllowed = false;
    SandboxDecisionDisposition disposition = SandboxDecisionDisposition::DeniedUnconfigured;
    SandboxCapabilityOrigin matchedOrigin = SandboxCapabilityOrigin::Unknown;
    SandboxCapabilityRights matchedRights = 0;
};

const char* sandboxCapabilityOriginName(SandboxCapabilityOrigin origin) noexcept;
const char* sandboxDecisionDispositionName(SandboxDecisionDisposition disposition) noexcept;

}  // namespace mosaic::process
