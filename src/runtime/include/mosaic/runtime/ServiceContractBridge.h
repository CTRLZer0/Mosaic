/*
 * Mosaic — Compatibility Engine to IPC policy bridge.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: cold-path materialization of service contracts into ServiceBroker.
 * Changelog:
 * - 2026-08-30: initial trust-gated service policy bridge.
 */
#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

#include <mosaic/compatibility/ServiceContract.h>
#include <mosaic/compatibility/ServiceSupportPack.h>
#include <mosaic/xpc/ServiceBroker.h>

namespace mosaic::runtime {

struct ServiceContractApplyOptions {
    /// Semantic trust inside an unsigned .mosaicpack is not source
    /// authentication. Host namespace exposure therefore remains opt-in even
    /// for HostExact/DifferentiallyVerified contracts.
    bool allowVerifiedHostServices = false;
    size_t diagnosticLimit = 64;
};

struct ServiceContractApplyResult {
    size_t applied = 0;
    size_t skipped = 0;
    size_t denied = 0;
    bool policyInstalled = false;
    std::vector<std::string> diagnostics;
};

struct ServiceSupportPackApplyResult {
    compatibility::ServiceSupportPackDirectoryResult load;
    ServiceContractApplyResult apply;
};

ServiceContractApplyResult applyServiceContracts(
    const compatibility::ServiceContractRegistry& registry,
    xpc::ServiceBroker& broker,
    ServiceContractApplyOptions options = {});

ServiceSupportPackApplyResult loadAndApplyServiceSupportPacks(
    const std::filesystem::path& directory,
    xpc::ServiceBroker& broker,
    ServiceContractApplyOptions options = {});

/// Convenience entry point used by ApplicationRuntime for the process-local
/// runner broker. Host service exposure stays disabled unless a trusted caller
/// explicitly opts in through the overload above.
ServiceSupportPackApplyResult loadAndApplyDefaultGuestServiceSupportPacks(
    const std::filesystem::path& directory,
    ServiceContractApplyOptions options = {});

}  // namespace mosaic::runtime
