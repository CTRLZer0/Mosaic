/*
 * Mosaic — XEC trace profiler contracts
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECTraceProfiler.h>

#include <cassert>

using namespace mosaic::exec;

int main() {
    const XECBlockKey a{.guestAddress = 0x1000, .generation = 1};
    const XECBlockKey b{.guestAddress = 0x1100, .generation = 1};
    const XECBlockKey c{.guestAddress = 0x1200, .generation = 1};
    const XECBlockKey d{.guestAddress = 0x1300, .generation = 1};

    XECTraceProfiler profiler({
        .maxEdges = 16,
        .minimumEdgeSamples = 8,
        .minimumConfidence = 0.80,
        .maximumTraceBlocks = 8,
    });

    // A stable 90/10 edge selects B, and B->D extends the trace.
    assert(profiler.recordTransition(a, b, 90));
    assert(profiler.recordTransition(a, c, 10));
    assert(profiler.recordTransition(b, d, 100));
    const auto dominant = profiler.dominantSuccessor(a);
    assert(dominant.has_value());
    assert(dominant->key.to == b);
    assert(dominant->executions == 90);
    assert(dominant->confidence >= 0.89 && dominant->confidence <= 0.91);

    const auto trace = profiler.selectTrace(a);
    assert(trace.size() == 3);
    assert(trace[0] == a);
    assert(trace[1] == b);
    assert(trace[2] == d);

    // Generation changes never inherit old transition history.
    const XECBlockKey a2{.guestAddress = 0x1000, .generation = 2};
    assert(!profiler.dominantSuccessor(a2).has_value());
    const auto coldTrace = profiler.selectTrace(a2);
    assert(coldTrace.size() == 1 && coldTrace[0] == a2);

    // Confidence below the configured floor terminates trace formation even
    // when the absolute sample count is high.
    XECTraceProfiler ambiguous({
        .maxEdges = 8,
        .minimumEdgeSamples = 4,
        .minimumConfidence = 0.75,
        .maximumTraceBlocks = 4,
    });
    assert(ambiguous.recordTransition(a, b, 50));
    assert(ambiguous.recordTransition(a, c, 50));
    assert(!ambiguous.dominantSuccessor(a).has_value());
    assert(ambiguous.selectTrace(a).size() == 1);

    // Cycles never append a repeated block.
    XECTraceProfiler cyclic({
        .maxEdges = 8,
        .minimumEdgeSamples = 1,
        .minimumConfidence = 1.0,
        .maximumTraceBlocks = 8,
    });
    assert(cyclic.recordTransition(a, b, 1));
    assert(cyclic.recordTransition(b, a, 1));
    const auto cycleTrace = cyclic.selectTrace(a);
    assert(cycleTrace.size() == 2);
    assert(cycleTrace[0] == a && cycleTrace[1] == b);

    // The edge table is hard bounded and evicts least-recently-observed data.
    XECTraceProfiler bounded({
        .maxEdges = 2,
        .minimumEdgeSamples = 1,
        .minimumConfidence = 1.0,
        .maximumTraceBlocks = 4,
    });
    assert(bounded.recordTransition(a, b, 1));
    assert(bounded.recordTransition(b, c, 1));
    assert(bounded.edgeCount() == 2);
    // Touch A->B so B->C becomes the LRU edge.
    assert(bounded.recordTransition(a, b, 1));
    assert(bounded.recordTransition(c, d, 1));
    assert(bounded.edgeCount() == 2);
    assert(bounded.dominantSuccessor(a).has_value());
    assert(!bounded.dominantSuccessor(b).has_value());

    assert(bounded.eraseBlock(a));
    assert(!bounded.dominantSuccessor(a).has_value());
    bounded.clear();
    assert(bounded.edgeCount() == 0);

    return 0;
}
