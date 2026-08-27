// Mosaic — policy-driven execution planning.
// SPDX-License-Identifier: AGPL-3.0-only
#include <mosaic/runtime/ExecutionPlanner.h>

#include <algorithm>

namespace mosaic::runtime {

namespace {

std::vector<exec::ProviderKind> preferenceOrder(compatibility::ExecutionPreference preference) {
    using enum exec::ProviderKind;
    switch (preference) {
        case compatibility::ExecutionPreference::Native:
            return {Native, AOT, DebugJIT, Interpreter};
        case compatibility::ExecutionPreference::AOT:
            return {AOT, Native, DebugJIT, Interpreter};
        case compatibility::ExecutionPreference::DebugJIT:
            return {DebugJIT, Native, AOT, Interpreter};
        case compatibility::ExecutionPreference::Interpreter:
            return {Interpreter, AOT, Native, DebugJIT};
        case compatibility::ExecutionPreference::Auto:
            // Prepared images avoid JIT entitlements on iOS. Native execution
            // remains the fallback whenever no prepared AOT artifact exists.
            return {AOT, Native, DebugJIT, Interpreter};
    }
    return {AOT, Native, DebugJIT, Interpreter};
}

const exec::ProviderSnapshot* find(const std::vector<exec::ProviderSnapshot>& candidates,
                                   exec::ProviderKind kind) {
    const auto found = std::find_if(candidates.begin(), candidates.end(), [&](const auto& item) {
        return item.kind == kind;
    });
    return found == candidates.end() ? nullptr : &*found;
}

}  // namespace

ExecutionPlan ExecutionPlanner::plan(
    compatibility::CompatibilityState compatibilityState,
    compatibility::ExecutionPreference preference,
    const std::vector<exec::ProviderSnapshot>& candidates) const {
    ExecutionPlan result;
    result.requestedPreference = preference;
    result.candidates = candidates;
    if (compatibilityState == compatibility::CompatibilityState::Unsupported) {
        result.rationale = "Compatibility analysis marked the application unsupported.";
        return result;
    }

    const auto order = preferenceOrder(preference);
    const exec::ProviderSnapshot* unprepared = nullptr;
    for (const auto kind : order) {
        const auto* candidate = find(candidates, kind);
        if (candidate == nullptr || !candidate->available) continue;
        if (!candidate->prepared) {
            if (candidate->kind == exec::ProviderKind::AOT &&
                (preference == compatibility::ExecutionPreference::Auto ||
                 preference == compatibility::ExecutionPreference::AOT)) {
                // AOT preparation is part of the normal launch workflow. Do
                // not silently downgrade to a slower interpreter merely
                // because the cached image has not been generated yet.
                unprepared = candidate;
                break;
            }
            if (unprepared == nullptr) unprepared = candidate;
            continue;
        }
    }

    if (unprepared != nullptr && unprepared->kind == exec::ProviderKind::AOT) {
        result.provider = unprepared->kind;
        result.providerName = unprepared->name;
        result.available = true;
        result.requiresPreparation = true;
        result.rationale = "Selected AOT provider; preparation is required before launch.";
        return result;
    }

    for (const auto kind : order) {
        const auto* candidate = find(candidates, kind);
        if (candidate == nullptr || !candidate->available || !candidate->prepared) continue;
        result.provider = candidate->kind;
        result.providerName = candidate->name;
        result.available = true;
        result.usesJIT = candidate->capabilities.jitEnabled;
        result.rationale = std::string("Selected prepared ") + candidate->name + " provider.";
        return result;
    }

    result.rationale = "No registered execution provider is currently prepared.";
    return result;
}

}  // namespace mosaic::runtime
