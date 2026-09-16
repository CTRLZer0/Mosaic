/*
 * Mosaic — curl runtime/tool provider.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: ABI-v1 wrapper around a curl tool build with renamed entry point.
 * Changelog:
 * - 2026-08-30: return from curl internals that call libc exit.
 * - 2026-08-29: initial provider.
 */
#include <mosaic/runtime/RuntimeProviderABI.h>
#include "../common/MosaicProviderStdio.h"

#include <atomic>
#include <string>
#include <vector>

// Package builds compile curl's tool entry with main renamed to mosaic_curl_main.
extern "C" int mosaic_curl_main(int argc, char* argv[]);

#ifndef MOSAIC_CURL_RUNTIME_VERSION
#define MOSAIC_CURL_RUNTIME_VERSION "0.0.0"
#endif

namespace {
using namespace mosaic::runtime::provider;

std::atomic<InvocationState*> activeInvocation{nullptr};

int runCurl(const MosaicRuntimeRequestV1* request, const MosaicRuntimeHostV1* host) {
    ValidatedRequest validated;
    if (!validHostABI(host) || !validateRequest(request, validated)) return 126;
    InvocationState state;
    InvocationState* expected = nullptr;
    if (!activeInvocation.compare_exchange_strong(expected, &state)) return 125;
    host->set_invocation_context(host->context, &state);
    if (!applyEnvironment(validated)) {
        host->set_invocation_context(host->context, nullptr);
        activeInvocation.store(nullptr);
        return 126;
    }
    StdioBridge stdio(host);
    if (!stdio.start(&state)) {
        host->set_invocation_context(host->context, nullptr);
        activeInvocation.store(nullptr);
        return 126;
    }
    std::vector<std::string> storage;
    auto argv = mutableArgv(validated, storage);
    struct CurlCall {
        int argc;
        char** argv;
    } call{static_cast<int>(validated.arguments.size()), argv.data()};
    const int result = runCatchingProcessExit([](void* context) -> int {
        auto* curl = static_cast<CurlCall*>(context);
        return mosaic_curl_main(curl->argc, curl->argv);
    }, &call);
    stdio.stop();
    host->set_invocation_context(host->context, nullptr);
    activeInvocation.store(nullptr);
    return result;
}

void stopCurl(void* context) {
    auto* state = static_cast<InvocationState*>(context);
    if (state != nullptr) state->stopRequested.store(true);
}

const MosaicRuntimeProviderV1 provider{
    MOSAIC_RUNTIME_PROVIDER_ABI_V1,
    // Keep the provider identity aligned with the package manifest.  The
    // runtime loader intentionally rejects a provider whose declared ID does
    // not match the active package, so using the historical `tool` namespace
    // here made the bundled curl provider fail its integrity check.
    "org.mosaic.runtime.curl",
    MOSAIC_CURL_RUNTIME_VERSION,
    (1ull << 0) | (1ull << 1) | (1ull << 2),
    runCurl,
    stopCurl,
};
}  // namespace

extern "C" const MosaicRuntimeProviderV1* mosaic_runtime_provider_v1(void) {
    return &provider;
}
