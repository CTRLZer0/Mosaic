// Mosaic — policy-driven execution planning.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <string>
#include <vector>

#include <mosaic/compatibility/CompatibilityProfile.h>
#include <mosaic/compatibility/ProcessSemantics.h>
#include <mosaic/exec/ProviderRegistry.h>

namespace mosaic::runtime {

struct ExecutionPlan {
    compatibility::ExecutionPreference requestedPreference =
        compatibility::ExecutionPreference::Auto;
    exec::ProviderKind provider = exec::ProviderKind::Unknown;
    std::string providerName;
    bool available = false;
    bool requiresPreparation = false;
    bool usesJIT = false;
    compatibility::ProcessSemanticsProfile processSemantics;
    compatibility::ProcessBackendPlan processBackend;
    std::string rationale;
    std::vector<exec::ProviderSnapshot> candidates;

    /// A selected provider is only launchable once all preparation work has
    /// completed.  In particular, the planner deliberately returns an
    /// available-but-unprepared AOT provider so the UI can explain the next
    /// step instead of silently falling back to a slower backend.
    bool isReady() const {
        return available && provider != exec::ProviderKind::Unknown && !requiresPreparation;
    }

    bool isProcessReady() const {
        return !processSemantics.usesProcessPrimitives() || processBackend.available;
    }
};

/// Selects an execution provider from registry metadata. The mobile frontend
/// supplies a compatibility profile and displays this result; it does not
/// contain backend-specific policy or if/else application workarounds.
class ExecutionPlanner {
public:
    ExecutionPlan plan(compatibility::CompatibilityState compatibilityState,
                       compatibility::ExecutionPreference preference,
                       const std::vector<exec::ProviderSnapshot>& candidates) const;
};

}  // namespace mosaic::runtime
