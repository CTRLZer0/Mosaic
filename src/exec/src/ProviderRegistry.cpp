// Mosaic — execution provider registry.
// SPDX-License-Identifier: AGPL-3.0-only
#include <mosaic/exec/ProviderRegistry.h>

#include <algorithm>
#include <mutex>

namespace mosaic::exec {

void ProviderRegistry::registerProvider(std::shared_ptr<ExecutionProvider> provider) {
    if (!provider) return;
    std::unique_lock lock(mutex_);
    const auto existing = std::find_if(providers_.begin(), providers_.end(), [&](const auto& item) {
        return item->kind() == provider->kind();
    });
    if (existing != providers_.end()) {
        *existing = std::move(provider);
    } else {
        providers_.push_back(std::move(provider));
    }
}

bool ProviderRegistry::prepareAll() {
    std::unique_lock lock(mutex_);
    bool allReady = true;
    for (const auto& provider : providers_) {
        if (provider->isAvailable() && !provider->prepare()) allReady = false;
    }
    return allReady;
}

std::vector<ProviderSnapshot> ProviderRegistry::snapshots() const {
    std::shared_lock lock(mutex_);
    std::vector<ProviderSnapshot> result;
    result.reserve(providers_.size());
    for (const auto& provider : providers_) {
        ProviderSnapshot snapshot;
        snapshot.kind = provider->kind();
        snapshot.name = std::string(provider->name());
        snapshot.available = provider->isAvailable();
        snapshot.prepared = provider->isPrepared();
        snapshot.capabilities = provider->capabilities();
        snapshot.capabilitiesPID = provider->capabilitiesProcessID();
        result.push_back(std::move(snapshot));
    }
    return result;
}

std::shared_ptr<ExecutionProvider> ProviderRegistry::provider(ProviderKind kind) const {
    std::shared_lock lock(mutex_);
    const auto found = std::find_if(providers_.begin(), providers_.end(), [&](const auto& item) {
        return item->kind() == kind;
    });
    return found == providers_.end() ? nullptr : *found;
}

const char* providerKindName(ProviderKind kind) {
    switch (kind) {
        case ProviderKind::Native: return "Native";
        case ProviderKind::Arm64DBT: return "ARM64 DBT";
        case ProviderKind::AOT: return "AOT";
        case ProviderKind::DebugJIT: return "Debug JIT";
        case ProviderKind::JailbreakJIT: return "Jailbreak JIT";
        case ProviderKind::Interpreter: return "Interpreter";
        case ProviderKind::Unknown: return "Unknown";
    }
    return "Unknown";
}

}  // namespace mosaic::exec
