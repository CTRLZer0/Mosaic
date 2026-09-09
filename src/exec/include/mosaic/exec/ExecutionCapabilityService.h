// Mosaic — process-scoped execution capability diagnostics.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <mosaic/exec/ProviderRegistry.h>

namespace mosaic::exec {

enum class ObservedJITState {
    Unavailable,
    Unverified,
    Ready,
};

struct ProcessExecutionCapabilities {
    mosaic::platform::ProcessId processID = 0;
    ObservedJITState jitState = ObservedJITState::Unavailable;
    std::vector<ProviderSnapshot> providers;
};

/// Read-only diagnostics: never prepares providers, attaches a debugger, or
/// allocates executable memory. Launch selection remains with ExecutionPlanner.
/// An extension must observe its own registry inside its own process.
class ExecutionCapabilityService {
public:
    explicit ExecutionCapabilityService(const ProviderRegistry& registry)
        : registry_(registry) {}

    /// Ready means a provider reports enabled JIT for this exact process. It
    /// does not certify guest compatibility or replace launch-time validation.
    ProcessExecutionCapabilities observeCurrentProcess() const;

private:
    const ProviderRegistry& registry_;
};

}  // namespace mosaic::exec
