/*
 * Mosaic — XEC trace materialization
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECTraceMaterializer.h>

#include <exception>
#include <memory>
#include <vector>

namespace mosaic::exec {

XECTraceMaterializeResult materializeXECTrace(
    std::span<const XECBlockKey> candidate,
    const XECTranslationCache& translations,
    XECTraceFallthroughResolver fallthroughResolver,
    void* resolverContext,
    XECTracePlanLimits limits) {
    XECTraceMaterializeResult result;
    if (candidate.empty()) {
        result.error = XECTraceMaterializeError::EmptyCandidate;
        result.diagnostic = "XEC trace materializer received an empty candidate";
        return result;
    }
    if (limits.maxBlocks == 0 || candidate.size() > limits.maxBlocks) {
        result.error = XECTraceMaterializeError::PlannerRejected;
        result.plannerError = XECTracePlanError::TooManyBlocks;
        result.diagnostic = "XEC trace candidate exceeds the configured block limit";
        return result;
    }

    try {
        std::vector<std::shared_ptr<const XIRTranslation>> retained;
        std::vector<XECTraceSourceBlock> source;
        retained.reserve(candidate.size());
        source.reserve(candidate.size());

        for (size_t index = 0; index < candidate.size(); ++index) {
            const XECBlockKey key = candidate[index];
            auto translation = translations.find(key);
            if (!translation) {
                result.error = XECTraceMaterializeError::MissingTranslation;
                result.diagnostic =
                    "XEC trace candidate references a missing translation generation";
                return result;
            }

            uint64_t fallthroughGuestAddress = 0;
            if (index + 1 < candidate.size()) {
                if (fallthroughResolver == nullptr) {
                    result.error = XECTraceMaterializeError::MissingFallthroughProof;
                    result.diagnostic =
                        "XEC trace candidate requires a frontend fallthrough resolver";
                    return result;
                }
                fallthroughGuestAddress = fallthroughResolver(resolverContext, key);
                if (fallthroughGuestAddress == 0) {
                    result.error = XECTraceMaterializeError::MissingFallthroughProof;
                    result.diagnostic =
                        "XEC trace frontend could not prove a required fallthrough edge";
                    return result;
                }
            }

            retained.push_back(translation);
            source.push_back({
                .key = key,
                .program = translation->instructions,
                .fallthroughGuestAddress = fallthroughGuestAddress,
            });
        }

        auto planned = buildXECTracePlan(source, limits);
        if (!planned.succeeded()) {
            result.error = XECTraceMaterializeError::PlannerRejected;
            result.plannerError = planned.error;
            result.diagnostic = std::move(planned.diagnostic);
            return result;
        }

        result.plan = std::move(planned.plan);
        return result;
    } catch (const std::exception&) {
        result.plan = {};
        result.error = XECTraceMaterializeError::AllocationFailure;
        result.diagnostic = "XEC trace materialization could not allocate bounded metadata";
        return result;
    } catch (...) {
        result.plan = {};
        result.error = XECTraceMaterializeError::AllocationFailure;
        result.diagnostic = "XEC trace materialization failed while retaining bounded metadata";
        return result;
    }
}

XECTraceMaterializeResult selectAndMaterializeXECTrace(
    const XECTraceProfiler& profiler,
    XECBlockKey start,
    const XECTranslationCache& translations,
    XECTraceFallthroughResolver fallthroughResolver,
    void* resolverContext,
    XECTracePlanLimits limits) {
    const auto candidate = profiler.selectTrace(start);
    if (candidate.empty()) {
        XECTraceMaterializeResult result;
        result.error = XECTraceMaterializeError::EmptyCandidate;
        result.diagnostic = "XEC trace profiler did not produce a materializable candidate";
        return result;
    }
    return materializeXECTrace(
        candidate, translations, fallthroughResolver, resolverContext, limits);
}

}  // namespace mosaic::exec
