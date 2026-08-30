/*
 * Mosaic — presentation transport contract tests.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/graphics/PresentationBridge.h>

#include <iostream>
#include <set>
#include <string>

using namespace mosaic::graphics;

namespace {
int fail(const char* message) {
    std::cerr << "presentation_backend_test: " << message << '\n';
    return 1;
}
}  // namespace

int main() {
    const auto transports = PresentationBridge::enumerateTransports();
    if (transports.size() != 5) return fail("unexpected presentation transport count");

    std::set<std::string> names;
    for (const auto& info : transports) {
        if (info.name.empty() || !names.emplace(info.name).second) {
            return fail("transport names must be unique and non-empty");
        }
    }

    PresentationRequirements diagnostic;
    diagnostic.requireGPU = false;
    diagnostic.requireCrossProcess = true;
    diagnostic.allowCPUReadback = true;
    const auto diagnosticChain = PresentationBridge::rankTransports(diagnostic);
    if (diagnosticChain.empty()) {
        return fail("cross-process transport has no portable fallback");
    }
    if (!PresentationBridge::transportSatisfies(diagnosticChain.front(), diagnostic)) {
        return fail("ranked transport does not satisfy its requirements");
    }

    PresentationRequirements strictGPU;
    strictGPU.requireGPU = true;
    strictGPU.requireCrossProcess = true;
    strictGPU.allowCPUReadback = false;
    strictGPU.allowHeadless = false;
    const auto strictSelection = PresentationBridge::selectTransport(strictGPU);
#if defined(__APPLE__)
    // IOSurface is the only transport currently modelled as both GPU-backed and
    // cross-process. If the platform probe cannot provide it, refusing the
    // request is safer than silently falling back to CPU readback.
    if (strictSelection.has_value() &&
        *strictSelection != PresentationTransport::IOSurface) {
        return fail("strict Apple GPU transport selected a non-IOSurface path");
    }
#else
    if (strictSelection.has_value()) {
        return fail("non-Apple build unexpectedly exposed a native GPU transport");
    }
#endif

    PresentationRequirements headless;
    headless.requireGPU = false;
    headless.requireCrossProcess = false;
    headless.allowCPUReadback = false;
    headless.allowHeadless = true;
    if (!PresentationBridge::transportSatisfies(PresentationTransport::Headless, headless)) {
        return fail("headless transport rejected explicit opt-in");
    }

    PresentationRequirements noFallback;
    noFallback.requireGPU = true;
    noFallback.requireCrossProcess = true;
    noFallback.allowCPUReadback = false;
    noFallback.allowHeadless = false;
    if (PresentationBridge::transportSatisfies(PresentationTransport::CPUReadback, noFallback) ||
        PresentationBridge::transportSatisfies(PresentationTransport::Headless, noFallback)) {
        return fail("strict transport requirements leaked into diagnostic fallbacks");
    }

    std::cout << "presentation backend contracts: ok\n";
    return 0;
}
