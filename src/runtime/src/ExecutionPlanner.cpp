/*
 * Mosaic — native ARM64 execution planning on desktop hosts.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: selection policy for the supported execution backend.
 * Changelog:
 * - 2026-09-11: macOS joins desktop provider selection; iOS keeps the AOT-only policy.
 * - 2026-09-08: desktop Windows/Linux hosts select Native JIT.
 * - 2026-08-28: make prepared/file-backed AOT the only product execution path.
 */
#include <mosaic/runtime/ExecutionPlanner.h>

#include <algorithm>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

namespace mosaic::runtime {

namespace {

const exec::ProviderSnapshot* find(const std::vector<exec::ProviderSnapshot>& candidates,
                                   exec::ProviderKind kind) {
    const auto found = std::find_if(candidates.begin(), candidates.end(), [&](const auto& item) {
        return item.kind == kind;
    });
    return found == candidates.end() ? nullptr : &*found;
}

#if defined(__APPLE__) && TARGET_OS_IOS && !TARGET_OS_MACCATALYST
ExecutionPlan planAOTOnly(compatibility::CompatibilityState compatibilityState,
                          compatibility::ExecutionPreference preference,
                          const std::vector<exec::ProviderSnapshot>& candidates) {
    ExecutionPlan result;
    result.requestedPreference = preference;
    result.candidates = candidates;
    if (compatibilityState == compatibility::CompatibilityState::Unsupported) {
        result.rationale = "Compatibility analysis marked the application unsupported.";
        return result;
    }

    // Mosaic's supported mobile/macOS product runtime is AOT-only. Legacy
    // profile values remain parseable so old profile packs do not break.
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
#else
ExecutionPlan planNativeDesktop(compatibility::CompatibilityState compatibilityState,
                                compatibility::ExecutionPreference preference,
                                const std::vector<exec::ProviderSnapshot>& candidates) {
    ExecutionPlan result;
    result.requestedPreference = preference;
    result.candidates = candidates;
    if (compatibilityState == compatibility::CompatibilityState::Unsupported) {
        result.rationale = "Compatibility analysis marked the application unsupported.";
        return result;
    }

    const auto* selected = find(candidates, exec::ProviderKind::Native);
    bool translated = false;
    if (selected == nullptr || !selected->available) {
        selected = find(candidates, exec::ProviderKind::Arm64DBT);
        translated = true;
    }
    if (selected == nullptr || !selected->available) {
        result.rationale =
            "Neither native ARM64 execution nor the ARM64 DBT backend is available.";
        return result;
    }

    result.provider = translated ? exec::ProviderKind::Arm64DBT : exec::ProviderKind::Native;
    result.providerName = selected->name;
    result.available = true;
    result.usesJIT = true;

    if (!selected->prepared) {
        result.requiresPreparation = true;
        result.rationale = translated
            ? "Selected Dynarmic ARM64 translation; preparation is required before launch."
            : "Selected the Native provider; executable memory must be enabled before launch.";
        return result;
    }

    result.rationale = translated
        ? "Selected Dynarmic ARM64-to-x86-64 dynamic translation."
        : "Selected Native ARM64 execution (same-ISA jump to LC_MAIN; no translation).";
    return result;
}
#endif

}  // namespace

ExecutionPlan ExecutionPlanner::plan(
    compatibility::CompatibilityState compatibilityState,
    compatibility::ExecutionPreference preference,
    const std::vector<exec::ProviderSnapshot>& candidates) const {
#if defined(__APPLE__) && TARGET_OS_IOS && !TARGET_OS_MACCATALYST
    return planAOTOnly(compatibilityState, preference, candidates);
#else
    return planNativeDesktop(compatibilityState, preference, candidates);
#endif
}

}  // namespace mosaic::runtime
