/*
 * Mosaic — XEC adaptive execution cost model
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: measured per-block/per-batch backend selection. Code-generation
 * strategy and work-submission API are modeled independently so classic Metal
 * and Metal 4 can coexist in one process and compete on the same compiled XIR.
 * Changelog:
 * - 2026-09-01: make Metal submission backend orthogonal to code strategy.
 * - 2026-09-01: model Metal function-stitching as an independent execution tier.
 * - 2026-09-01: require enough baseline samples, explore every viable Metal tier,
 *   and estimate compilation cost with EWMA rather than historical minimum.
 * - 2026-09-01: split end-to-end Metal cost into submission, queue and GPU execution telemetry.
 * - 2026-09-01: initial CPU/Metal-hot/Metal-dataflow auto-tuning model.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <shared_mutex>
#include <unordered_map>

#include <mosaic/exec/XECBlock.h>

namespace mosaic::exec {

enum class XECBackendVariant : uint8_t {
    CPU = 0,
    MetalHot,
    MetalDataflow,
    MetalStitched,
};

enum class XECSubmissionBackend : uint8_t {
    CPU = 0,
    ClassicMetal,
    Metal4,
};

enum class XECAdaptiveDecisionReason : uint8_t {
    CPUWarmup = 0,
    CPUOnly,
    Exploration,
    MeasuredWinner,
    InsufficientSpeedup,
};

struct XECMetalBackendAvailability {
    bool submission = false;
    bool metalHot = false;
    bool metalDataflow = false;
    bool metalStitched = false;
    bool metalHotResident = false;
    bool metalDataflowResident = false;
    bool metalStitchedResident = false;
};

struct XECVariantAvailability {
    bool cpu = true;
    XECMetalBackendAvailability classicMetal{};
    XECMetalBackendAvailability metal4{};

    // Compatibility surface for pre multi-Metal callers. These fields are
    // interpreted as classic-Metal availability only.
    bool metalHot = false;
    bool metalDataflow = false;
    bool metalHotResident = false;
    bool metalDataflowResident = false;
    bool metalStitched = false;
    bool metalStitchedResident = false;
};

struct XECAdaptiveCostConfig {
    uint64_t explorationAfterExecutions = 32;
    uint64_t minimumSamplesForWinner = 3;
    double ewmaWeight = 0.20;
    double minimumSpeedupRatio = 1.05;
};

struct XECExecutionTiming {
    uint64_t endToEndNanoseconds = 0;
    uint64_t submissionNanoseconds = 0;
    uint64_t queueNanoseconds = 0;
    uint64_t gpuNanoseconds = 0;
};

struct XECCostEstimate {
    uint64_t samples = 0;
    double estimatedBatchNanoseconds = 0.0;
    double estimatedSubmissionNanoseconds = 0.0;
    double estimatedQueueNanoseconds = 0.0;
    double estimatedGPUNanoseconds = 0.0;
    uint64_t bestBatchNanoseconds = 0;
    double compilationNanoseconds = 0.0;
    uint64_t compilationSamples = 0;
};

struct XECAdaptiveDecision {
    XECBackendVariant variant = XECBackendVariant::CPU;
    XECSubmissionBackend submissionBackend = XECSubmissionBackend::CPU;
    XECAdaptiveDecisionReason reason = XECAdaptiveDecisionReason::CPUWarmup;
    bool probe = false;
    double estimatedBatchNanoseconds = 0.0;
};

class XECAdaptiveCostModel {
public:
    explicit XECAdaptiveCostModel(XECAdaptiveCostConfig config = {});

    [[nodiscard]] bool recordExecution(XECBlockKey block,
                                       XECBackendVariant variant,
                                       XECSubmissionBackend submissionBackend,
                                       size_t contextCount,
                                       uint64_t elapsedNanoseconds);

    [[nodiscard]] bool recordExecutionTiming(XECBlockKey block,
                                             XECBackendVariant variant,
                                             XECSubmissionBackend submissionBackend,
                                             size_t contextCount,
                                             const XECExecutionTiming& timing);

    [[nodiscard]] bool recordExecution(XECBlockKey block,
                                       XECBackendVariant variant,
                                       size_t contextCount,
                                       uint64_t elapsedNanoseconds) {
        return recordExecution(
            block, variant,
            variant == XECBackendVariant::CPU
                ? XECSubmissionBackend::CPU
                : XECSubmissionBackend::ClassicMetal,
            contextCount, elapsedNanoseconds);
    }

    [[nodiscard]] bool recordExecutionTiming(XECBlockKey block,
                                             XECBackendVariant variant,
                                             size_t contextCount,
                                             const XECExecutionTiming& timing) {
        return recordExecutionTiming(
            block, variant,
            variant == XECBackendVariant::CPU
                ? XECSubmissionBackend::CPU
                : XECSubmissionBackend::ClassicMetal,
            contextCount, timing);
    }

    /// Compilation is keyed only by code strategy. Classic Metal and Metal 4
    /// can submit the same compiled pipeline on the same device, so recording a
    /// second synthetic compilation cost would bias the scheduler.
    [[nodiscard]] bool recordCompilation(XECBlockKey block,
                                         XECBackendVariant variant,
                                         uint64_t elapsedNanoseconds);

    [[nodiscard]] std::optional<XECCostEstimate> estimate(
        XECBlockKey block,
        XECBackendVariant variant,
        XECSubmissionBackend submissionBackend,
        size_t contextCount) const;

    [[nodiscard]] std::optional<XECCostEstimate> estimate(
        XECBlockKey block,
        XECBackendVariant variant,
        size_t contextCount) const {
        return estimate(
            block, variant,
            variant == XECBackendVariant::CPU
                ? XECSubmissionBackend::CPU
                : XECSubmissionBackend::ClassicMetal,
            contextCount);
    }

    [[nodiscard]] XECAdaptiveDecision decide(
        XECBlockKey block,
        size_t contextCount,
        uint64_t blockExecutionCount,
        uint64_t expectedRemainingExecutions,
        const XECVariantAvailability& availability) const;

    void eraseBlock(XECBlockKey block);
    void clear();

private:
    struct SampleKey {
        XECBlockKey block;
        XECBackendVariant variant = XECBackendVariant::CPU;
        XECSubmissionBackend submissionBackend = XECSubmissionBackend::CPU;
        uint32_t contextBucket = 1;

        [[nodiscard]] bool operator==(const SampleKey&) const noexcept = default;
    };

    struct SampleKeyHash {
        [[nodiscard]] size_t operator()(const SampleKey& key) const noexcept;
    };

    struct SampleStats {
        uint64_t samples = 0;
        double ewmaNanoseconds = 0.0;
        double ewmaSubmissionNanoseconds = 0.0;
        double ewmaQueueNanoseconds = 0.0;
        double ewmaGPUNanoseconds = 0.0;
        uint64_t bestNanoseconds = 0;
    };

    struct CompileKey {
        XECBlockKey block;
        XECBackendVariant variant = XECBackendVariant::CPU;

        [[nodiscard]] bool operator==(const CompileKey&) const noexcept = default;
    };

    struct CompileKeyHash {
        [[nodiscard]] size_t operator()(const CompileKey& key) const noexcept;
    };

    struct CompileStats {
        uint64_t samples = 0;
        double ewmaNanoseconds = 0.0;
    };

    [[nodiscard]] static uint32_t contextBucket(size_t contextCount) noexcept;

    XECAdaptiveCostConfig config_;
    mutable std::shared_mutex mutex_;
    std::unordered_map<SampleKey, SampleStats, SampleKeyHash> samples_;
    std::unordered_map<CompileKey, CompileStats, CompileKeyHash> compileCosts_;
};

}  // namespace mosaic::exec
