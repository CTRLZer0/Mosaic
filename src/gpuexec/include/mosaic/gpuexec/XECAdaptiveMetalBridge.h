/*
 * Mosaic — XEC adaptive Metal scheduler bridge
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: converts live Metal backend capability/residency and completed
 * submission metrics into the backend-neutral XEC adaptive scheduler contract.
 * It deliberately owns no session state and performs no implicit waits.
 * Changelog:
 * - 2026-09-01: initial Metal Hot/Dataflow/Stitched scheduling bridge.
 */
#pragma once

#include <cstddef>
#include <cstdint>

#include <mosaic/exec/XECAdaptiveScheduler.h>
#include <mosaic/gpuexec/GPUExecutionEngine.h>

namespace mosaic::gpuexec {

/// Per-block eligibility and residency visible to adaptive routing. Eligibility
/// answers whether the block may still be attempted on a variant; a Failed
/// snapshot suppresses that variant even when the device supports the feature.
struct XECMetalVariantState {
    bool hotEligible = true;
    bool dataflowEligible = true;
    bool stitchedEligible = true;
    HotBlockSnapshot hot{};
    HotBlockSnapshot dataflow{};
    HotBlockSnapshot stitched{};
};

/// Maps live Metal capability and block state into the portable scheduler's
/// availability contract. Missing/Compiling artifacts remain available but are
/// nonresident so compilation cost is correctly amortized by the cost model.
[[nodiscard]] exec::XECVariantAvailability xecMetalVariantAvailability(
    const Capabilities& capabilities,
    const XECMetalVariantState& state) noexcept;

/// Records one already-completed Metal submission in the adaptive scheduler.
/// The caller supplies the variant identity because all optimized Metal tiers
/// intentionally share one SubmissionMetrics ABI and one V3 submission ring.
[[nodiscard]] bool xecRecordMetalSubmission(
    exec::XECAdaptiveScheduler& scheduler,
    exec::XECBlockKey block,
    exec::XECBackendVariant variant,
    const SubmissionMetrics& metrics,
    uint64_t executedInstructions,
    size_t readyContexts,
    bool resident);

/// Convenience adapter for a completed ticket. This function never waits: if
/// the ticket is still in flight or metrics are unavailable it returns false.
[[nodiscard]] bool xecRecordCompletedMetalSubmission(
    exec::XECAdaptiveScheduler& scheduler,
    exec::XECBlockKey block,
    exec::XECBackendVariant variant,
    const GPUExecutionSession& session,
    SubmissionTicket ticket,
    uint64_t executedInstructions,
    size_t readyContexts,
    bool resident);

}  // namespace mosaic::gpuexec
