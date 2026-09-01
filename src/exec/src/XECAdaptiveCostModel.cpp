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

struct Candidate {
    XECBackendVariant variant = XECBackendVariant::CPU;
    XECSubmissionBackend submission = XECSubmissionBackend::CPU;
};

[[nodiscard]] size_t mixHash(size_t seed, size_t value) noexcept {
    seed ^= value + static_cast<size_t>(0x9e3779b97f4a7c15ULL) +
            (seed << 6U) + (seed >> 2U);
    return seed;
}

[[nodiscard]] std::array<XECBackendVariant, 3> metalExplorationOrder(
    size_t contextCount) noexcept {
    if (contextCount == 1) {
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

[[nodiscard]] constexpr std::array<XECSubmissionBackend, 2>
metalSubmissionOrder() noexcept {
    return {
        XECSubmissionBackend::ClassicMetal,
        XECSubmissionBackend::Metal4,
    };
}

[[nodiscard]] XECMetalBackendAvailability classicAvailability(
    const XECVariantAvailability& availability) noexcept {
    XECMetalBackendAvailability result = availability.classicMetal;
    result.submission = result.submission || availability.metalHot ||
                        availability.metalDataflow || availability.metalStitched;
    result.metalHot = result.metalHot || availability.metalHot;
    result.metalDataflow = result.metalDataflow || availability.metalDataflow;
    result.metalStitched = result.metalStitched || availability.metalStitched;
    result.metalHotResident = result.metalHotResident || availability.metalHotResident;
    result.metalDataflowResident =
        result.metalDataflowResident || availability.metalDataflowResident;
    result.metalStitchedResident =
        result.metalStitchedResident || availability.metalStitchedResident;
    return result;
}

[[nodiscard]] XECMetalBackendAvailability backendAvailability(
    XECSubmissionBackend backend,
    const XECVariantAvailability& availability) noexcept {
    switch (backend) {
        case XECSubmissionBackend::ClassicMetal:
            return classicAvailability(availability);
        case XECSubmissionBackend::Metal4:
            return availability.metal4;
        case XECSubmissionBackend::CPU:
            break;
    }
    return {};
}

[[nodiscard]] bool candidateAvailable(
    XECBackendVariant variant,
    XECSubmissionBackend backend,
    const XECVariantAvailability& availability) noexcept {
    if (variant == XECBackendVariant::CPU)
        return backend == XECSubmissionBackend::CPU && availability.cpu;
    if (backend == XECSubmissionBackend::CPU) return false;

    const auto metal = backendAvailability(backend, availability);
    if (!metal.submission) return false;
    switch (variant) {
        case XECBackendVariant::MetalHot: return metal.metalHot;
        case XECBackendVariant::MetalDataflow: return metal.metalDataflow;
        case XECBackendVariant::MetalStitched: return metal.metalStitched;
        case XECBackendVariant::CPU: break;
    }
    return false;
}

[[nodiscard]] bool candidateResident(
    XECBackendVariant variant,
    XECSubmissionBackend backend,
    const XECVariantAvailability& availability) noexcept {
    if (variant == XECBackendVariant::CPU)
        return backend == XECSubmissionBackend::CPU;
    const auto metal = backendAvailability(backend, availability);
    switch (variant) {
        case XECBackendVariant::MetalHot: return metal.metalHotResident;
        case XECBackendVariant::MetalDataflow: return metal.metalDataflowResident;
        case XECBackendVariant::MetalStitched: return metal.metalStitchedResident;
        case XECBackendVariant::CPU: break;
    }
    return false;
}

[[nodiscard]] Candidate firstAvailableMetalCandidate(
    size_t contextCount,
    const XECVariantAvailability& availability) noexcept {
    for (const auto variant : metalExplorationOrder(contextCount)) {
        for (const auto backend : metalSubmissionOrder()) {
            if (candidateAvailable(variant, backend, availability))
                return {.variant = variant, .submission = backend};
        }
    }
    return {};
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
    if (!(config_.minimumSpeedupRatio >= 1.0) ||
        !std::isfinite(config_.minimumSpeedupRatio))
        config_.minimumSpeedupRatio = 1.05;
    if (config_.minimumSamplesForWinner == 0) config_.minimumSamplesForWinner = 1;
}

size_t XECAdaptiveCostModel::SampleKeyHash::operator()(
    const SampleKey& key) const noexcept {
    size_t hash = XECBlockKeyHash{}(key.block);
    hash = mixHash(hash, static_cast<size_t>(key.variant));
    hash = mixHash(hash, static_cast<size_t>(key.submissionBackend));
    return mixHash(hash, key.contextBucket);
}

size_t XECAdaptiveCostModel::CompileKeyHash::operator()(
    const CompileKey& key) const noexcept {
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

bool XECAdaptiveCostModel::recordExecution(
    XECBlockKey block,
    XECBackendVariant variant,
    XECSubmissionBackend submissionBackend,
    size_t contextCount,
    uint64_t elapsedNanoseconds) {
    return recordExecutionTiming(
        block, variant, submissionBackend, contextCount,
        XECExecutionTiming{.endToEndNanoseconds = elapsedNanoseconds});
}

bool XECAdaptiveCostModel::recordExecutionTiming(
    XECBlockKey block,
    XECBackendVariant variant,
    XECSubmissionBackend submissionBackend,
    size_t contextCount,
    const XECExecutionTiming& timing) {
    if (contextCount == 0 || timing.endToEndNanoseconds == 0) return false;
    if ((variant == XECBackendVariant::CPU) !=
        (submissionBackend == XECSubmissionBackend::CPU)) return false;

    const SampleKey key{
        .block = block,
        .variant = variant,
        .submissionBackend = submissionBackend,
        .contextBucket = contextBucket(contextCount),
    };
    std::unique_lock lock(mutex_);
    auto& stats = samples_[key];
    updateEWMA(stats.ewmaNanoseconds, timing.endToEndNanoseconds, config_.ewmaWeight);
    updateEWMA(stats.ewmaSubmissionNanoseconds,
               timing.submissionNanoseconds, config_.ewmaWeight);
    updateEWMA(stats.ewmaQueueNanoseconds,
               timing.queueNanoseconds, config_.ewmaWeight);
    updateEWMA(stats.ewmaGPUNanoseconds,
               timing.gpuNanoseconds, config_.ewmaWeight);

    if (stats.samples == 0)
        stats.bestNanoseconds = timing.endToEndNanoseconds;
    else
        stats.bestNanoseconds = std::min(stats.bestNanoseconds,
                                        timing.endToEndNanoseconds);

    if (stats.samples != std::numeric_limits<uint64_t>::max()) ++stats.samples;
    return true;
}

bool XECAdaptiveCostModel::recordCompilation(
    XECBlockKey block,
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
    XECSubmissionBackend submissionBackend,
    size_t contextCount) const {
    if (contextCount == 0) return std::nullopt;
    if ((variant == XECBackendVariant::CPU) !=
        (submissionBackend == XECSubmissionBackend::CPU)) return std::nullopt;

    std::shared_lock lock(mutex_);
    const SampleKey sampleKey{
        .block = block,
        .variant = variant,
        .submissionBackend = submissionBackend,
        .contextBucket = contextBucket(contextCount),
    };
    const auto sample = samples_.find(sampleKey);
    if (sample == samples_.end() || sample->second.samples == 0)
        return std::nullopt;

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
    if (contextCount == 0) {
        return {
            .variant = XECBackendVariant::CPU,
            .submissionBackend = XECSubmissionBackend::CPU,
            .reason = XECAdaptiveDecisionReason::CPUOnly,
        };
    }

    if (!availability.cpu) {
        const Candidate candidate = firstAvailableMetalCandidate(contextCount, availability);
        return {
            .variant = candidate.variant,
            .submissionBackend = candidate.submission,
            .reason = XECAdaptiveDecisionReason::CPUOnly,
        };
    }

    const auto cpu = estimate(
        block, XECBackendVariant::CPU, XECSubmissionBackend::CPU, contextCount);
    if (!cpu.has_value() || cpu->samples < config_.minimumSamplesForWinner) {
        return {
            .variant = XECBackendVariant::CPU,
            .submissionBackend = XECSubmissionBackend::CPU,
            .reason = XECAdaptiveDecisionReason::CPUWarmup,
        };
    }

    if (blockExecutionCount >= config_.explorationAfterExecutions) {
        for (const auto variant : metalExplorationOrder(contextCount)) {
            for (const auto backend : metalSubmissionOrder()) {
                if (!candidateAvailable(variant, backend, availability)) continue;
                const auto candidate = estimate(block, variant, backend, contextCount);
                if (!candidate.has_value() ||
                    candidate->samples < config_.minimumSamplesForWinner) {
                    return {
                        .variant = variant,
                        .submissionBackend = backend,
                        .reason = XECAdaptiveDecisionReason::Exploration,
                        .probe = true,
                        .estimatedBatchNanoseconds = cpu->estimatedBatchNanoseconds,
                    };
                }
            }
        }
    }

    Candidate winner{};
    double winnerCost = cpu->estimatedBatchNanoseconds;
    bool measuredAlternative = false;

    for (const auto variant : metalExplorationOrder(contextCount)) {
        for (const auto backend : metalSubmissionOrder()) {
            if (!candidateAvailable(variant, backend, availability)) continue;
            const auto candidate = estimate(block, variant, backend, contextCount);
            if (!candidate.has_value() ||
                candidate->samples < config_.minimumSamplesForWinner) continue;
            measuredAlternative = true;

            double cost = candidate->estimatedBatchNanoseconds;
            if (!candidateResident(variant, backend, availability)) {
                if (candidate->compilationSamples == 0 ||
                    expectedRemainingExecutions == 0) continue;
                cost += candidate->compilationNanoseconds /
                        static_cast<double>(expectedRemainingExecutions);
            }
            if (cost < winnerCost) {
                winner = {.variant = variant, .submission = backend};
                winnerCost = cost;
            }
        }
    }

    if (winner.variant == XECBackendVariant::CPU) {
        return {
            .variant = XECBackendVariant::CPU,
            .submissionBackend = XECSubmissionBackend::CPU,
            .reason = measuredAlternative
                ? XECAdaptiveDecisionReason::InsufficientSpeedup
                : XECAdaptiveDecisionReason::CPUOnly,
            .estimatedBatchNanoseconds = cpu->estimatedBatchNanoseconds,
        };
    }

    const double requiredMaximum =
        cpu->estimatedBatchNanoseconds / config_.minimumSpeedupRatio;
    if (!(winnerCost <= requiredMaximum)) {
        return {
            .variant = XECBackendVariant::CPU,
            .submissionBackend = XECSubmissionBackend::CPU,
            .reason = XECAdaptiveDecisionReason::InsufficientSpeedup,
            .estimatedBatchNanoseconds = cpu->estimatedBatchNanoseconds,
        };
    }

    return {
        .variant = winner.variant,
        .submissionBackend = winner.submission,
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
