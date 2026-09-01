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
#include <mosaic/runtime/ServiceContractBridge.h>

#include <mosaic/xpc/GuestIPC.h>

#include <utility>

namespace mosaic::runtime {
namespace {

void addDiagnostic(ServiceContractApplyResult& result,
                   const ServiceContractApplyOptions& options,
                   std::string message) {
    if (result.diagnostics.size() < options.diagnosticLimit) {
        result.diagnostics.push_back(std::move(message));
    }
}

}  // namespace

ServiceContractApplyResult applyServiceContracts(
    const compatibility::ServiceContractRegistry& registry,
    xpc::ServiceBroker& broker,
    ServiceContractApplyOptions options) {
    ServiceContractApplyResult result;
    xpc::ServicePolicyLayer policy;

    for (const auto& contract : registry.snapshot()) {
        if (!contract.executable()) {
            policy.deniedServices.insert(contract.serviceName);
            ++result.skipped;
            ++result.denied;
            addDiagnostic(result, options,
                          contract.serviceName +
                              ": contract is not executable at its current trust level");
            continue;
        }

        switch (contract.strategy) {
            case compatibility::ServiceStrategy::Unsupported:
                policy.deniedServices.insert(contract.serviceName);
                ++result.applied;
                ++result.denied;
                break;

            case compatibility::ServiceStrategy::Alias:
            case compatibility::ServiceStrategy::Provider:
                policy.aliases.insert_or_assign(contract.serviceName,
                                                contract.target);
                ++result.applied;
                break;

            case compatibility::ServiceStrategy::HostService:
                if (!options.allowVerifiedHostServices) {
                    policy.deniedServices.insert(contract.serviceName);
                    ++result.skipped;
                    ++result.denied;
                    addDiagnostic(
                        result, options,
                        contract.serviceName +
                            ": verified host semantics are present but host namespace exposure is not authorized by the caller");
                    break;
                }
                if (contract.serviceName != contract.target) {
                    policy.aliases.insert_or_assign(contract.serviceName,
                                                    contract.target);
                }
                policy.hostServices.insert(contract.target);
                ++result.applied;
                break;
        }
    }

    std::string policyError;
    result.policyInstalled =
        broker.replaceContractPolicy(std::move(policy), &policyError);
    if (!result.policyInstalled) {
        addDiagnostic(result, options,
                      "service policy rejected: " + policyError);
    }
    return result;
}

ServiceSupportPackApplyResult loadAndApplyServiceSupportPacks(
    const std::filesystem::path& directory,
    xpc::ServiceBroker& broker,
    ServiceContractApplyOptions options) {
    ServiceSupportPackApplyResult result;
    compatibility::ServiceContractRegistry registry;
    result.load = compatibility::ServiceSupportPack::applyDirectory(directory,
                                                                    registry);
    result.apply = applyServiceContracts(registry, broker, options);
    return result;
}

ServiceSupportPackApplyResult loadAndApplyDefaultGuestServiceSupportPacks(
    const std::filesystem::path& directory,
    ServiceContractApplyOptions options) {
    return loadAndApplyServiceSupportPacks(
        directory, xpc::defaultGuestIPCBridge(), options);
}

}  // namespace mosaic::runtime
