// Mosaic — execution provider registry.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <memory>
#include <shared_mutex>
#include <string>
#include <vector>

#include <mosaic/exec/ExecutionProvider.h>

namespace mosaic::exec {

struct ProviderSnapshot {
    ProviderKind kind = ProviderKind::Unknown;
    std::string name;
    bool available = false;
    bool prepared = false;
    JITCapabilities capabilities;
    mosaic::platform::ProcessId capabilitiesPID = 0;
};

/// Owns provider registration and exposes stable diagnostics for the planner
/// and frontend. Providers are ordered by registration priority; the planner
/// remains responsible for the policy-specific selection.
class ProviderRegistry {
public:
    void registerProvider(std::shared_ptr<ExecutionProvider> provider);
    bool prepareAll();
    std::vector<ProviderSnapshot> snapshots() const;
    std::shared_ptr<ExecutionProvider> provider(ProviderKind kind) const;

private:
    // Frontends can inspect providers while a launch worker prepares them.
    // Keep the registry itself synchronized; provider calls are made while
    // holding the corresponding registry lock so snapshots never observe a
    // half-updated lifecycle state.
    mutable std::shared_mutex mutex_;
    std::vector<std::shared_ptr<ExecutionProvider>> providers_;
};

const char* providerKindName(ProviderKind kind);

}  // namespace mosaic::exec
