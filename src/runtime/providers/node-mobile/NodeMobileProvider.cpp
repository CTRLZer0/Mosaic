/*
 * Mosaic — Node.js mobile runtime provider.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Thin ABI-v1 wrapper around nodejs-mobile's stable node_start entry.
 * Changelog: 2026-08-29 — initial provider.
 */
#include <mosaic/runtime/RuntimeProviderABI.h>
#include "../common/MosaicProviderStdio.h"

#include <atomic>
#include <string>
#include <vector>

extern "C" int node_start(int argc, char* argv[]);

#ifndef MOSAIC_NODE_RUNTIME_VERSION
#define MOSAIC_NODE_RUNTIME_VERSION "0.0.0"
#endif

namespace {
using namespace mosaic::runtime::provider;

std::atomic<InvocationState*> activeInvocation{nullptr};

int runNode(const MosaicRuntimeRequestV1* request, const MosaicRuntimeHostV1* host) {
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
    const int result = node_start(request->argc, argv.data());
    stdio.stop();
    host->set_invocation_context(host->context, nullptr);
    activeInvocation.store(nullptr);
    return result;
}

void stopNode(void* context) {
    auto* state = static_cast<InvocationState*>(context);
    if (state != nullptr) state->stopRequested.store(true);
    raise(SIGTERM);
}

const MosaicRuntimeProviderV1 provider{
    MOSAIC_RUNTIME_PROVIDER_ABI_V1,
    "org.mosaic.runtime.node",
    MOSAIC_NODE_RUNTIME_VERSION,
    (1ull << 0) | (1ull << 1) | (1ull << 2) | (1ull << 3) | (1ull << 4),
    runNode,
    stopNode,
};
}  // namespace

extern "C" const MosaicRuntimeProviderV1* mosaic_runtime_provider_v1(void) {
    return &provider;
}
