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

struct FallthroughProof {
    XECBlockKey key{};
    uint64_t nextGuestAddress = 0;
};

struct FallthroughTable {
    std::array<FallthroughProof, 3> entries{};
};

uint64_t resolveFallthrough(void* context, XECBlockKey block) noexcept {
    if (context == nullptr) return 0;
    const auto& table = *static_cast<const FallthroughTable*>(context);
    for (const auto& entry : table.entries) {
        if (entry.key == block) return entry.nextGuestAddress;
    }
    return 0;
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
    assert(cache.insert(a, programA, diagnostic));
    assert(cache.insert(b, programB, diagnostic));
    assert(cache.insert(c, programC, diagnostic));

    XECTraceProfiler profiler({
        .maxEdges = 16,
        .minimumEdgeSamples = 4,
        .minimumConfidence = 0.80,
        .maximumTraceBlocks = 3,
    });
    assert(profiler.recordTransition(a, b, 12));
    assert(profiler.recordTransition(b, c, 10));

    FallthroughTable proofs{{
        {.key = a, .nextGuestAddress = b.guestAddress},
        {.key = b, .nextGuestAddress = c.guestAddress},
        {.key = c, .nextGuestAddress = 0},
    }};

    const auto materialized = selectAndMaterializeXECTrace(
        profiler, a, cache, resolveFallthrough, &proofs,
        {.maxBlocks = 3, .maxInstructions = 64});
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
    const auto withoutResolver = materializeXECTrace(
        candidate, cache, nullptr, nullptr,
        {.maxBlocks = 3, .maxInstructions = 64});
    assert(!withoutResolver.succeeded());
    assert(withoutResolver.error == XECTraceMaterializeError::MissingFallthroughProof);

    auto wrongProofs = proofs;
    wrongProofs.entries[0].nextGuestAddress = 0xDEAD;
    const auto wrongEdge = materializeXECTrace(
        candidate, cache, resolveFallthrough, &wrongProofs,
        {.maxBlocks = 3, .maxInstructions = 64});
    assert(!wrongEdge.succeeded());
    assert(wrongEdge.error == XECTraceMaterializeError::PlannerRejected);
    assert(wrongEdge.plannerError == XECTracePlanError::UnprovenFallthrough);

    const auto tooManyBlocks = materializeXECTrace(
        candidate, cache, resolveFallthrough, &proofs,
        {.maxBlocks = 2, .maxInstructions = 64});
    assert(!tooManyBlocks.succeeded());
    assert(tooManyBlocks.error == XECTraceMaterializeError::PlannerRejected);
    assert(tooManyBlocks.plannerError == XECTracePlanError::TooManyBlocks);

    // Exact generation identity is mandatory. An adjacent/newer translation at
    // the same guest address cannot silently satisfy an old profiled edge.
    assert(cache.erase(b));
    const XECBlockKey newerB{.guestAddress = b.guestAddress, .generation = b.generation + 1};
    assert(cache.insert(newerB, programB, diagnostic));
    const auto staleGeneration = materializeXECTrace(
        candidate, cache, resolveFallthrough, &proofs,
        {.maxBlocks = 3, .maxInstructions = 64});
    assert(!staleGeneration.succeeded());
    assert(staleGeneration.error == XECTraceMaterializeError::MissingTranslation);

    const std::array<XECBlockKey, 0> emptyCandidate{};
    const auto empty = materializeXECTrace(
        emptyCandidate, cache, resolveFallthrough, &proofs);
    assert(!empty.succeeded());
    assert(empty.error == XECTraceMaterializeError::EmptyCandidate);

    return 0;
}
