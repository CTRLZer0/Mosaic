/*
 * Mosaic — XEC adaptive Metal scheduler bridge
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: maps code-strategy residency plus simultaneous classic-Metal/Metal-4
 * submission capabilities into the backend-neutral adaptive scheduler.
 * Changelog:
 * - 2026-09-01: route Classic Metal and Metal 4 as independent submission transports.
 * - 2026-09-01: add unified route-driven preparation and submission helpers.
 * - 2026-09-01: expose CPU/prepare/await/ready adaptive route states.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

#include <mosaic/exec/XECAdaptiveScheduler.h>
#include <mosaic/gpuexec/GPUExecutionEngine.h>
#include <mosaic/gpuexec/MetalRuntimeCapabilities.h>

namespace mosaic::gpuexec {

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

struct XECMetalRoute {
    exec::XECAdaptiveDecision decision{};
    XECMetalRouteState state = XECMetalRouteState::CPUReady;
    HotBlockHandle handle = 0;
};

[[nodiscard]] exec::XECVariantAvailability xecMetalVariantAvailability(
    const Capabilities& capabilities,
    const MetalRuntimeCapabilities& runtimeCapabilities,
    const XECMetalVariantState& state) noexcept;

/// Compatibility overload. Runtime capabilities are queried with documented
/// APIs only; callers with a cached snapshot should prefer the explicit form.
[[nodiscard]] exec::XECVariantAvailability xecMetalVariantAvailability(
    const Capabilities& capabilities,
    const XECMetalVariantState& state) noexcept;

[[nodiscard]] std::optional<XECMetalRoute> xecSelectMetalRoute(
    const exec::XECAdaptiveScheduler& scheduler,
    exec::XECBlockKey block,
    size_t contextCount,
    uint64_t expectedRemainingExecutions,
    const Capabilities& capabilities,
    const MetalRuntimeCapabilities& runtimeCapabilities,
    const XECMetalVariantState& state);

[[nodiscard]] std::optional<XECMetalRoute> xecSelectMetalRoute(
    const exec::XECAdaptiveScheduler& scheduler,
    exec::XECBlockKey block,
    size_t contextCount,
    uint64_t expectedRemainingExecutions,
    const Capabilities& capabilities,
    const XECMetalVariantState& state);

[[nodiscard]] bool xecPrepareMetalRoute(
    GPUExecutionSession& session,
    const XECMetalRoute& route,
    std::span<const MicroOp> program,
    HotBlockHandle& handle,
    std::string& diagnostic);

[[nodiscard]] bool xecSubmitMetalRoute(
    GPUExecutionSession& session,
    const XECMetalRoute& route,
    std::span<const uint32_t> contextIndices,
    SubmissionTicket& ticket,
    std::string& diagnostic);

[[nodiscard]] bool xecRecordMetalSubmission(
    exec::XECAdaptiveScheduler& scheduler,
    exec::XECBlockKey block,
    exec::XECBackendVariant variant,
    exec::XECSubmissionBackend submissionBackend,
    const SubmissionMetrics& metrics,
    uint64_t executedInstructions,
    size_t readyContexts,
    bool resident);

[[nodiscard]] bool xecRecordCompletedMetalSubmission(
    exec::XECAdaptiveScheduler& scheduler,
    exec::XECBlockKey block,
    exec::XECBackendVariant variant,
    exec::XECSubmissionBackend submissionBackend,
    const GPUExecutionSession& session,
    SubmissionTicket ticket,
    uint64_t executedInstructions,
    size_t readyContexts,
    bool resident);

}  // namespace mosaic::gpuexec
