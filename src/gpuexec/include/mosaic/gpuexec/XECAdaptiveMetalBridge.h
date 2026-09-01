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
 * - 2026-09-01: add unified route-driven preparation and submission helpers.
 * - 2026-09-01: expose CPU/prepare/await/ready adaptive route states.
 * - 2026-09-01: initial Metal Hot/Dataflow/Stitched scheduling bridge.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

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

enum class XECMetalRouteState : uint8_t {
    CPUReady = 0,
    PrepareMetal,
    AwaitMetal,
    MetalReady,
};

/// One nonblocking routing result. PrepareMetal means the caller should start
/// compilation for `decision.variant`; AwaitMetal means compilation has already
/// started and CPU work may continue instead of waiting; MetalReady carries the
/// resident V3 hot-block handle that can be submitted immediately.
struct XECMetalRoute {
    exec::XECAdaptiveDecision decision{};
    XECMetalRouteState state = XECMetalRouteState::CPUReady;
    HotBlockHandle handle = 0;
};

/// Maps live Metal capability and block state into the portable scheduler's
/// availability contract. Missing/Compiling artifacts remain available but are
/// nonresident so compilation cost is correctly amortized by the cost model.
[[nodiscard]] exec::XECVariantAvailability xecMetalVariantAvailability(
    const Capabilities& capabilities,
    const XECMetalVariantState& state) noexcept;

/// Combines the adaptive scheduler decision with live artifact state. This is
/// intentionally a pure routing operation: it does not compile, submit, wait or
/// mutate the session, making it safe to call from a runner scheduling loop.
[[nodiscard]] std::optional<XECMetalRoute> xecSelectMetalRoute(
    const exec::XECAdaptiveScheduler& scheduler,
    exec::XECBlockKey block,
    size_t contextCount,
    uint64_t expectedRemainingExecutions,
    const Capabilities& capabilities,
    const XECMetalVariantState& state);

/// Starts the preparation requested by a PrepareMetal route through the proper
/// V3 API. The runner does not need a Hot/Dataflow/Stitched switch of its own.
/// This call starts work only; asynchronous pipeline compilation is never waited.
[[nodiscard]] bool xecPrepareMetalRoute(
    GPUExecutionSession& session,
    const XECMetalRoute& route,
    std::span<const MicroOp> program,
    HotBlockHandle& handle,
    std::string& diagnostic);

/// Submits a resident MetalReady route through the common V3 submission ring.
/// CPU/Prepare/Await routes are rejected explicitly instead of being silently
/// converted into another execution model.
[[nodiscard]] bool xecSubmitMetalRoute(
    GPUExecutionSession& session,
    const XECMetalRoute& route,
    std::span<const uint32_t> contextIndices,
    SubmissionTicket& ticket,
    std::string& diagnostic);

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
