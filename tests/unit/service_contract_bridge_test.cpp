/*
 * Mosaic — service-contract runtime bridge tests.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/runtime/ServiceContractBridge.h>

#include <cassert>
#include <utility>

using namespace mosaic;

namespace {

compatibility::ServiceContract makeContract(
    const char* name, compatibility::ServiceStrategy strategy,
    compatibility::SemanticTrust trust, const char* target) {
    compatibility::ServiceContract contract;
    contract.serviceName = name;
    contract.strategy = strategy;
    contract.trust = trust;
    contract.origin = compatibility::SemanticOrigin::SupportPack;
    contract.target = target;
    return contract;
}

}  // namespace

int main() {
    xpc::ServiceBrokerConfig config;
    config.useHostLaunchd = false;
    config.logConnections = false;
    xpc::ServiceBroker broker(std::move(config));

    compatibility::ServiceContractRegistry registry;
    assert(registry.install(makeContract(
        "com.apple.virtual", compatibility::ServiceStrategy::Alias,
        compatibility::SemanticTrust::DifferentiallyVerified,
        "dev.mosaic.provider")));
    assert(registry.install(makeContract(
        "com.apple.host", compatibility::ServiceStrategy::HostService,
        compatibility::SemanticTrust::HostExact, "com.apple.host")));
    assert(registry.install(makeContract(
        "com.apple.missing", compatibility::ServiceStrategy::Unsupported,
        compatibility::SemanticTrust::Observed, "")));
    assert(registry.install(makeContract(
        "com.apple.untrusted-host", compatibility::ServiceStrategy::HostService,
        compatibility::SemanticTrust::Observed, "com.apple.untrusted-host")));

    // Unsigned support-pack policy never opens the host namespace by default.
    const auto safeResult = runtime::applyServiceContracts(registry, broker);
    assert(safeResult.policyInstalled);
    assert(broker.resolveName("com.apple.virtual") == "dev.mosaic.provider");
    assert(!broker.resolveName("com.apple.host").has_value());
    assert(!broker.resolveName("com.apple.missing").has_value());
    assert(!broker.resolveName("com.apple.untrusted-host").has_value());
    assert(!broker.hostLookupAllowed("com.apple.host"));

    runtime::ServiceContractApplyOptions trustedOptions;
    trustedOptions.allowVerifiedHostServices = true;
    const auto trustedResult =
        runtime::applyServiceContracts(registry, broker, trustedOptions);
    assert(trustedResult.policyInstalled);
    assert(broker.resolveName("com.apple.host") == "com.apple.host");
    assert(broker.hostLookupAllowed("com.apple.host"));
    assert(!broker.hostLookupAllowed("com.apple.untrusted-host"));

    // A contract-only alias cycle is rejected atomically, preserving the last
    // valid policy instead of partially installing a bad update.
    compatibility::ServiceContractRegistry cyclic;
    assert(cyclic.install(makeContract(
        "cycle.a", compatibility::ServiceStrategy::Alias,
        compatibility::SemanticTrust::DifferentiallyVerified, "cycle.b")));
    assert(cyclic.install(makeContract(
        "cycle.b", compatibility::ServiceStrategy::Alias,
        compatibility::SemanticTrust::DifferentiallyVerified, "cycle.a")));
    const auto cycleResult =
        runtime::applyServiceContracts(cyclic, broker, trustedOptions);
    assert(!cycleResult.policyInstalled);
    assert(broker.hostLookupAllowed("com.apple.host"));

    compatibility::ServiceContractRegistry empty;
    const auto cleared = runtime::applyServiceContracts(empty, broker);
    assert(cleared.policyInstalled);
    assert(broker.resolveName("com.apple.virtual") == "com.apple.virtual");
    assert(!broker.hostLookupAllowed("com.apple.host"));

    return 0;
}
