/*
 * Mosaic — XEC adaptive execution cost model
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECAdaptiveCostModel.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <mutex>

namespace mosaic::exec {
namespace {

[[nodiscard]] size_t mixHash(size_t seed, size_t value) noexcept {
    seed ^= value + static_cast<size_t>(0x9e3779b97f4a7c15ULL) + (seed << 6U) + (seed >> 2U);
    return seed;
}

[[nodiscard]] std::array<XECBackendVariant, 3> metalExplorationOrder(
    size_t contextCount) noexcept {
    if (contextCount == 1) {
        // Dataflow directly attacks single-vCPU ILP; stitching is then tested
        // before full source specialization because its compilation/cache cost
        // is expected to be lower when many blocks share the same shape.
        return {
            XECBackendVariant::MetalDataflow,
            XECBackendVariant::MetalStitched,
            XECBackendVariant::MetalHot,
        };
    }
    return {
        XECBackendVariant::MetalStitched,
        XECBackendVariant::MetalHot,
        XECBackendVariant::MetalDataflow,
    };
}

[[nodiscard]] XECBackendVariant firstAvailableMetalVariant(
    size_t contextCount,
    const XECVariantAvailability& availability) noexcept {
    for (const auto variant : metalExplorationOrder(contextCount)) {
        if (variant == XECBackendVariant::MetalHot && availability.metalHot) return variant;
        if (variant == XECBackendVariant::MetalDataflow && availability.metalDataflow) return variant;
        if (variant == XECBackendVariant::MetalStitched && availability.metalStitched) return variant;
    }
    return XECBackendVariant::CPU;
}

void updateEWMA(double& estimate,
                uint64_t value,
                double weight) noexcept {
    if (value == 0) return;
    if (estimate == 0.0) {
        estimate = static_cast<double>(value);
        return;
    }
    estimate = weight * static_cast<double>(value) + (1.0 - weight) * estimate;
}

}  // namespace

XECAdaptiveCostModel::XECAdaptiveCostModel(XECAdaptiveCostConfig config)
    : config_(config) {
    if (!(config_.ewmaWeight > 0.0 && config_.ewmaWeight <= 1.0))
        config_.ewmaWeight = 0.20;
    if (!(config_.minimumSpeedupRatio >= 1.0) || !std::isfinite(config_.minimumSpeedupRatio))
        config_.minimumSpeedupRatio = 1.05;
    if (config_.minimumSamplesForWinner == 0) config_.minimumSamplesForWinner = 1;
}

size_t XECAdaptiveCostModel::SampleKeyHash::operator()(const SampleKey& key) const noexcept {
    size_t hash = XECBlockKeyHash{}(key.block);
    hash = mixHash(hash, static_cast<size_t>(key.variant));
    return mixHash(hash, key.contextBucket);
}

size_t XECAdaptiveCostModel::CompileKeyHash::operator()(const CompileKey& key) const noexcept {
    size_t hash = XECBlockKeyHash{}(key.block);
    return mixHash(hash, static_cast<size_t>(key.variant));
}

uint32_t XECAdaptiveCostModel::contextBucket(size_t contextCount) noexcept {
    if (contextCount <= 1) return 1;
    constexpr uint32_t kMaximumBucket = 1U << 30U;
    uint32_t bucket = 1;
    while (bucket < contextCount && bucket < kMaximumBucket) bucket <<= 1U;
    return bucket;
}

bool XECAdaptiveCostModel::variantAvailable(
    XECBackendVariant variant,
    const XECVariantAvailability& availability) const noexcept {
    switch (variant) {
        case XECBackendVariant::CPU: return availability.cpu;
        case XECBackendVariant::MetalHot: return availability.metalHot;
        case XECBackendVariant::MetalDataflow: return availability.metalDataflow;
        case XECBackendVariant::MetalStitched: return availability.metalStitched;
    }
    return false;
}

bool XECAdaptiveCostModel::variantResident(
    XECBackendVariant variant,
    const XECVariantAvailability& availability) const noexcept {
    switch (variant) {
        case XECBackendVariant::CPU: return true;
        case XECBackendVariant::MetalHot: return availability.metalHotResident;
        case XECBackendVariant::MetalDataflow: return availability.metalDataflowResident;
        case XECBackendVariant::MetalStitched: return availability.metalStitchedResident;
    }
    return false;
}

bool XECAdaptiveCostModel::recordExecution(XECBlockKey block,
                                           XECBackendVariant variant,
                                           size_t contextCount,
                                           uint64_t elapsedNanoseconds) {
    return recordExecutionTiming(
        block, variant, contextCount,
        XECExecutionTiming{.endToEndNanoseconds = elapsedNanoseconds});
}

bool XECAdaptiveCostModel::recordExecutionTiming(
    XECBlockKey block,
    XECBackendVariant variant,
    size_t contextCount,
    const XECExecutionTiming& timing) {
    if (contextCount == 0 || timing.endToEndNanoseconds == 0) return false;

    const SampleKey key{block, variant, contextBucket(contextCount)};
    std::unique_lock lock(mutex_);
    auto& stats = samples_[key];
    updateEWMA(stats.ewmaNanoseconds, timing.endToEndNanoseconds, config_.ewmaWeight);
    updateEWMA(stats.ewmaSubmissionNanoseconds, timing.submissionNanoseconds, config_.ewmaWeight);
    updateEWMA(stats.ewmaQueueNanoseconds, timing.queueNanoseconds, config_.ewmaWeight);
    updateEWMA(stats.ewmaGPUNanoseconds, timing.gpuNanoseconds, config_.ewmaWeight);

    if (stats.samples == 0)
        stats.bestNanoseconds = timing.endToEndNanoseconds;
    else
        stats.bestNanoseconds = std::min(stats.bestNanoseconds, timing.endToEndNanoseconds);

    if (stats.samples != std::numeric_limits<uint64_t>::max()) ++stats.samples;
    return true;
}

bool XECAdaptiveCostModel::recordCompilation(XECBlockKey block,
                                             XECBackendVariant variant,
                                             uint64_t elapsedNanoseconds) {
    if (variant == XECBackendVariant::CPU || elapsedNanoseconds == 0) return false;
    std::unique_lock lock(mutex_);
    auto& stats = compileCosts_[CompileKey{block, variant}];
    updateEWMA(stats.ewmaNanoseconds, elapsedNanoseconds, config_.ewmaWeight);
    if (stats.samples != std::numeric_limits<uint64_t>::max()) ++stats.samples;
    return true;
}

std::optional<XECCostEstimate> XECAdaptiveCostModel::estimate(
    XECBlockKey block,
    XECBackendVariant variant,
    size_t contextCount) const {
    if (contextCount == 0) return std::nullopt;
    std::shared_lock lock(mutex_);
    const SampleKey sampleKey{block, variant, contextBucket(contextCount)};
    const auto sample = samples_.find(sampleKey);
    if (sample == samples_.end() || sample->second.samples == 0) return std::nullopt;

    double compileNanoseconds = 0.0;
    uint64_t compileSamples = 0;
    const auto compile = compileCosts_.find(CompileKey{block, variant});
    if (compile != compileCosts_.end()) {
        compileNanoseconds = compile->second.ewmaNanoseconds;
        compileSamples = compile->second.samples;
    }
    return XECCostEstimate{
        .samples = sample->second.samples,
        .estimatedBatchNanoseconds = sample->second.ewmaNanoseconds,
        .estimatedSubmissionNanoseconds = sample->second.ewmaSubmissionNanoseconds,
        .estimatedQueueNanoseconds = sample->second.ewmaQueueNanoseconds,
        .estimatedGPUNanoseconds = sample->second.ewmaGPUNanoseconds,
        .bestBatchNanoseconds = sample->second.bestNanoseconds,
        .compilationNanoseconds = compileNanoseconds,
        .compilationSamples = compileSamples,
    };
}

XECAdaptiveDecision XECAdaptiveCostModel::decide(
    XECBlockKey block,
    size_t contextCount,
    uint64_t blockExecutionCount,
    uint64_t expectedRemainingExecutions,
    const XECVariantAvailability& availability) const {
    if (!availability.cpu || contextCount == 0) {
        return {
            .variant = firstAvailableMetalVariant(contextCount, availability),
            .reason = XECAdaptiveDecisionReason::CPUOnly,
        };
    }

    const auto cpu = estimate(block, XECBackendVariant::CPU, contextCount);
    if (!cpu.has_value() || cpu->samples < config_.minimumSamplesForWinner) {
        return {
            .variant = XECBackendVariant::CPU,
            .reason = XECAdaptiveDecisionReason::CPUWarmup,
        };
    }

    if (blockExecutionCount >= config_.explorationAfterExecutions) {
        for (const auto variant : metalExplorationOrder(contextCount)) {
            if (!variantAvailable(variant, availability)) continue;
            const auto candidate = estimate(block, variant, contextCount);
            if (!candidate.has_value() || candidate->samples < config_.minimumSamplesForWinner) {
                return {
                    .variant = variant,
                    .reason = XECAdaptiveDecisionReason::Exploration,
                    .probe = true,
                    .estimatedBatchNanoseconds = cpu->estimatedBatchNanoseconds,
                };
            }
        }
    }

    XECBackendVariant winner = XECBackendVariant::CPU;
    double winnerCost = cpu->estimatedBatchNanoseconds;
    bool measuredAlternative = false;

    for (const auto variant : metalExplorationOrder(contextCount)) {
        if (!variantAvailable(variant, availability)) continue;
        const auto candidate = estimate(block, variant, contextCount);
        if (!candidate.has_value() || candidate->samples < config_.minimumSamplesForWinner) continue;
        measuredAlternative = true;

        double cost = candidate->estimatedBatchNanoseconds;
        if (!variantResident(variant, availability)) {
            if (candidate->compilationSamples == 0 || expectedRemainingExecutions == 0)
                continue;
            cost += candidate->compilationNanoseconds /
                    static_cast<double>(expectedRemainingExecutions);
        }
        if (cost < winnerCost) {
            winner = variant;
            winnerCost = cost;
        }
    }

    if (winner == XECBackendVariant::CPU) {
        return {
            .variant = XECBackendVariant::CPU,
            .reason = measuredAlternative
                ? XECAdaptiveDecisionReason::InsufficientSpeedup
                : XECAdaptiveDecisionReason::CPUOnly,
            .estimatedBatchNanoseconds = cpu->estimatedBatchNanoseconds,
        };
    }

    const double requiredMaximum = cpu->estimatedBatchNanoseconds / config_.minimumSpeedupRatio;
    if (!(winnerCost <= requiredMaximum)) {
        return {
            .variant = XECBackendVariant::CPU,
            .reason = XECAdaptiveDecisionReason::InsufficientSpeedup,
            .estimatedBatchNanoseconds = cpu->estimatedBatchNanoseconds,
        };
    }

    return {
        .variant = winner,
        .reason = XECAdaptiveDecisionReason::MeasuredWinner,
        .estimatedBatchNanoseconds = winnerCost,
    };
}

void XECAdaptiveCostModel::eraseBlock(XECBlockKey block) {
    std::unique_lock lock(mutex_);
    for (auto iterator = samples_.begin(); iterator != samples_.end();) {
        if (iterator->first.block == block)
            iterator = samples_.erase(iterator);
        else
            ++iterator;
    }
    for (auto iterator = compileCosts_.begin(); iterator != compileCosts_.end();) {
        if (iterator->first.block == block)
            iterator = compileCosts_.erase(iterator);
        else
            ++iterator;
    }
}

void XECAdaptiveCostModel::clear() {
    std::unique_lock lock(mutex_);
    samples_.clear();
    compileCosts_.clear();
}

}  // namespace mosaic::exec
