/*
 * Mosaic — typed sandbox filesystem capabilities.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/process/SandboxCapability.h>

namespace mosaic::process {

const char* sandboxCapabilityOriginName(SandboxCapabilityOrigin origin) noexcept {
    switch (origin) {
    case SandboxCapabilityOrigin::ApplicationBundle: return "application-bundle";
    case SandboxCapabilityOrigin::PrivateData: return "private-data";
    case SandboxCapabilityOrigin::Cache: return "cache";
    case SandboxCapabilityOrigin::Temporary: return "temporary";
    case SandboxCapabilityOrigin::SystemRuntime: return "system-runtime";
    case SandboxCapabilityOrigin::MosaicRuntime: return "mosaic-runtime";
    case SandboxCapabilityOrigin::UserGrant: return "user-grant";
    case SandboxCapabilityOrigin::Workspace: return "workspace";
    case SandboxCapabilityOrigin::Compatibility: return "compatibility";
    case SandboxCapabilityOrigin::Unknown: return "unknown";
    }
    return "unknown";
}

const char* sandboxDecisionDispositionName(SandboxDecisionDisposition disposition) noexcept {
    switch (disposition) {
    case SandboxDecisionDisposition::DeniedUnconfigured: return "denied-unconfigured";
    case SandboxDecisionDisposition::DeniedUnsafePath: return "denied-unsafe-path";
    case SandboxDecisionDisposition::DeniedNoCapability: return "denied-no-capability";
    case SandboxDecisionDisposition::AllowedCapability: return "allowed-capability";
    case SandboxDecisionDisposition::AllowedAuditBypass: return "allowed-audit-bypass";
    case SandboxDecisionDisposition::AllowedDisabledBypass: return "allowed-disabled-bypass";
    }
    return "denied-unconfigured";
}

}  // namespace mosaic::process
