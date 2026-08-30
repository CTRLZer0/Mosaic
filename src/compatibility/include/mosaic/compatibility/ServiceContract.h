/*
 * Mosaic — service compatibility contract model.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: deterministic contracts for virtual bootstrap/XPC service routing.
 * Changelog:
 * - 2026-08-30: initial service contract registry.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <mosaic/compatibility/SemanticContract.h>

namespace mosaic::compatibility {

enum class ServiceStrategy : uint8_t {
    Unsupported,
    Alias,
    HostService,
    Provider,
};

/// A service contract describes how a macOS bootstrap/XPC name should be
/// resolved. Support packs carry only symbolic names/IDs; executable provider
/// code remains inside Mosaic and host-service forwarding is separately gated
/// by runtime trust policy.
struct ServiceContract {
    std::string serviceName;
    ServiceStrategy strategy = ServiceStrategy::Unsupported;
    SemanticTrust trust = SemanticTrust::ABIOnly;
    SemanticOrigin origin = SemanticOrigin::RuntimeTrace;
    std::string target;
    uint32_t precedence = 0;

    bool wellFormed() const noexcept;
};

class ServiceContractRegistry {
public:
    bool install(ServiceContract contract, std::string* error = nullptr);
    const ServiceContract* find(std::string_view serviceName) const noexcept;
    std::vector<ServiceContract> snapshot() const;
    void clear() noexcept;
    size_t size() const noexcept { return contracts_.size(); }

private:
    std::unordered_map<std::string, ServiceContract> contracts_;
};

const char* serviceStrategyName(ServiceStrategy strategy) noexcept;

}  // namespace mosaic::compatibility
