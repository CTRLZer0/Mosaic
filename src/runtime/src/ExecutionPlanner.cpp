/*
 * Mosaic — policy-driven execution planning.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: selection policy for the supported execution backend.
 * Changelog:
 * - 2026-08-28: make prepared/file-backed AOT the only product execution path.
 */
#include <mosaic/runtime/ExecutionPlanner.h>

#include <algorithm>

namespace mosaic::runtime {

namespace {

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

    // Mosaic's supported product runtime is AOT-only. Legacy profile values
    // (Native, DebugJIT, Interpreter) remain parseable so old profile packs do
    // not break, but they no longer change provider selection. Host-native
    // execution may still exist in developer tools/tests and is intentionally
    // outside this product planner.
    const auto* aot = find(candidates, exec::ProviderKind::AOT);
    if (aot == nullptr || !aot->available) {
        result.rationale =
            "AOT is the only supported execution provider and is currently unavailable.";
        return result;
    }

    result.provider = exec::ProviderKind::AOT;
    result.providerName = aot->name;
    result.available = true;
    result.usesJIT = false;

    if (!aot->prepared) {
        result.requiresPreparation = true;
        result.rationale =
            "Selected the AOT provider; preparation is required before launch.";
        return result;
    }

    if (!aot->capabilities.fileBackedExec) {
        result.available = false;
        result.rationale =
            "The AOT provider is prepared but does not expose file-backed execution.";
        return result;
    }

    result.rationale = "Selected prepared AOT provider (JIT-free runtime policy).";
    return result;
}

}  // namespace mosaic::runtime
