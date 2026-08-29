/*
 * Mosaic — Bun runtime provider.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: ABI-v1 wrapper for Mosaic's iOS Bun port entry point.
 * Changelog: 2026-08-29 — initial provider.
 */
#include <mosaic/runtime/RuntimeProviderABI.h>
#include "../common/MosaicProviderStdio.h"

#include <atomic>
#include <string>
#include <vector>

// The iOS Bun port exports this narrow C entry instead of coupling Mosaic to
// Bun's internal Rust/C++ symbols. The package build owns the adaptation layer.
extern "C" int mosaic_bun_start(int argc, char* argv[]);

#ifndef MOSAIC_BUN_RUNTIME_VERSION
#define MOSAIC_BUN_RUNTIME_VERSION "0.0.0"
#endif

namespace {
using namespace mosaic::runtime::provider;

std::atomic<InvocationState*> activeInvocation{nullptr};

int runBun(const MosaicRuntimeRequestV1* request, const MosaicRuntimeHostV1* host) {
    if (request == nullptr || host == nullptr || host->abi_version != MOSAIC_RUNTIME_PROVIDER_ABI_V1) return 126;
    InvocationState state;
    InvocationState* expected = nullptr;
    if (!activeInvocation.compare_exchange_strong(expected, &state)) return 125;
    host->set_invocation_context(host->context, &state);
    applyEnvironment(request);
    StdioBridge stdio(host);
    if (!stdio.start(&state)) {
        host->set_invocation_context(host->context, nullptr);
        activeInvocation.store(nullptr);
        return 126;
    }
    std::vector<std::string> storage;
    auto argv = mutableArgv(request, storage);
    const int result = mosaic_bun_start(request->argc, argv.data());
    stdio.stop();
    host->set_invocation_context(host->context, nullptr);
    activeInvocation.store(nullptr);
    return result;
}

void stopBun(void* context) {
    auto* state = static_cast<InvocationState*>(context);
    if (state != nullptr) state->stopRequested.store(true);
    raise(SIGTERM);
}

const MosaicRuntimeProviderV1 provider{
    MOSAIC_RUNTIME_PROVIDER_ABI_V1,
    "org.mosaic.runtime.bun",
    MOSAIC_BUN_RUNTIME_VERSION,
    (1ull << 0) | (1ull << 1) | (1ull << 2) | (1ull << 3) | (1ull << 4),
    runBun,
    stopBun,
};
}  // namespace

extern "C" const MosaicRuntimeProviderV1* mosaic_runtime_provider_v1(void) {
    return &provider;
}
