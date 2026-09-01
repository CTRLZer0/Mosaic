/*
 * Mosaic — XEC trace materializer contracts
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECTraceMaterializer.h>

#include <array>
#include <cassert>
#include <cstdint>
#include <string>

using namespace mosaic::exec;

namespace {

XIRInstruction op(XIROpcode opcode,
                  uint32_t destination = 0,
                  uint32_t source0 = 0,
                  uint32_t source1 = 0,
                  uint64_t immediate = 0) {
    return {
        .opcode = static_cast<uint32_t>(opcode),
        .destination = destination,
        .source0 = source0,
        .source1 = source1,
        .immediate = immediate,
    };
}

}  // namespace

int main() {
    const XECBlockKey a{.guestAddress = 0x1000, .generation = 1};
    const XECBlockKey b{.guestAddress = 0x1010, .generation = 4};
    const XECBlockKey c{.guestAddress = 0x1020, .generation = 2};

    const std::array programA = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, 7),
        op(XIROpcode::MoveImmediate, 1, 0, 0, 9),
        op(XIROpcode::Add, 2, 0, 1),
    };
    const std::array programB = {
        op(XIROpcode::BitXor, 3, 2, 1),
        op(XIROpcode::Move, 4, 3),
    };
    const std::array programC = {
        op(XIROpcode::BitAnd, 5, 4, 0),
        op(XIROpcode::ShiftLeft, 6, 5, 1),
    };

    XECTranslationCache cache({.maxBlocks = 8, .maxInstructions = 64});
    std::string diagnostic;
    assert(cache.insert(
        a, programA, diagnostic, {.fallthroughGuestAddress = b.guestAddress}));
    assert(cache.insert(
        b, programB, diagnostic, {.fallthroughGuestAddress = c.guestAddress}));
    assert(cache.insert(c, programC, diagnostic));

    XECTraceProfiler profiler({
        .maxEdges = 16,
        .minimumEdgeSamples = 4,
        .minimumConfidence = 0.80,
        .maximumTraceBlocks = 3,
    });
    assert(profiler.recordTransition(a, b, 12));
    assert(profiler.recordTransition(b, c, 10));

    const auto materialized = selectAndMaterializeXECTrace(
        profiler, a, cache, {.maxBlocks = 3, .maxInstructions = 64});
    assert(materialized.succeeded());
    assert(materialized.plannerError == XECTracePlanError::None);
    assert(materialized.plan.boundaries.size() == 3);
    assert(materialized.plan.boundaries[0].key == a);
    assert(materialized.plan.boundaries[1].key == b);
    assert(materialized.plan.boundaries[2].key == c);
    assert(materialized.plan.program.size() ==
           programA.size() + programB.size() + programC.size());
    assert(materialized.plan.fingerprint != 0);

    const std::array candidate = {a, b, c};

    XECTranslationCache missingProofCache({.maxBlocks = 8, .maxInstructions = 64});
    assert(missingProofCache.insert(a, programA, diagnostic));
    assert(missingProofCache.insert(
        b, programB, diagnostic, {.fallthroughGuestAddress = c.guestAddress}));
    assert(missingProofCache.insert(c, programC, diagnostic));
    const auto missingProof = materializeXECTrace(
        candidate, missingProofCache, {.maxBlocks = 3, .maxInstructions = 64});
    assert(!missingProof.succeeded());
    assert(missingProof.error == XECTraceMaterializeError::MissingFallthroughProof);

    XECTranslationCache wrongEdgeCache({.maxBlocks = 8, .maxInstructions = 64});
    assert(wrongEdgeCache.insert(
        a, programA, diagnostic, {.fallthroughGuestAddress = 0xDEAD}));
    assert(wrongEdgeCache.insert(
        b, programB, diagnostic, {.fallthroughGuestAddress = c.guestAddress}));
    assert(wrongEdgeCache.insert(c, programC, diagnostic));
    const auto wrongEdge = materializeXECTrace(
        candidate, wrongEdgeCache, {.maxBlocks = 3, .maxInstructions = 64});
    assert(!wrongEdge.succeeded());
    assert(wrongEdge.error == XECTraceMaterializeError::PlannerRejected);
    assert(wrongEdge.plannerError == XECTracePlanError::UnprovenFallthrough);

    const auto tooManyBlocks = materializeXECTrace(
        candidate, cache, {.maxBlocks = 2, .maxInstructions = 64});
    assert(!tooManyBlocks.succeeded());
    assert(tooManyBlocks.error == XECTraceMaterializeError::PlannerRejected);
    assert(tooManyBlocks.plannerError == XECTracePlanError::TooManyBlocks);

    // Exact generation identity is mandatory. An adjacent/newer translation at
    // the same guest address cannot silently satisfy an old profiled edge.
    assert(cache.erase(b));
    const XECBlockKey newerB{.guestAddress = b.guestAddress, .generation = b.generation + 1};
    assert(cache.insert(
        newerB, programB, diagnostic, {.fallthroughGuestAddress = c.guestAddress}));
    const auto staleGeneration = materializeXECTrace(
        candidate, cache, {.maxBlocks = 3, .maxInstructions = 64});
    assert(!staleGeneration.succeeded());
    assert(staleGeneration.error == XECTraceMaterializeError::MissingTranslation);

    const std::array<XECBlockKey, 0> emptyCandidate{};
    const auto empty = materializeXECTrace(emptyCandidate, cache);
    assert(!empty.succeeded());
    assert(empty.error == XECTraceMaterializeError::EmptyCandidate);

    return 0;
}
