/*
 * Mosaic — Node.js mobile runtime provider.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: ABI-v1 wrapper around nodejs-mobile with bundled npm/npx dispatch.
 * Changelog:
 * - 2026-08-29: resolve bundled npm/npx relative to the provider package.
 * - 2026-08-29: initial provider.
 */
#include <mosaic/runtime/RuntimeProviderABI.h>
#include "../common/MosaicProviderStdio.h"

#include <dlfcn.h>

#include <atomic>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

extern "C" int node_start(int argc, char* argv[]);

#ifndef MOSAIC_NODE_RUNTIME_VERSION
#define MOSAIC_NODE_RUNTIME_VERSION "0.0.0"
#endif

namespace {
using namespace mosaic::runtime::provider;

std::atomic<InvocationState*> activeInvocation{nullptr};

std::string commandName(std::string_view command) {
    const size_t slash = command.find_last_of('/');
    if (slash != std::string_view::npos) command.remove_prefix(slash + 1);
    return std::string(command);
}

std::filesystem::path packageRoot() {
    Dl_info info{};
    if (dladdr(reinterpret_cast<const void*>(&packageRoot), &info) == 0 || info.dli_fname == nullptr) return {};
    // Package layout: <root>/lib/NodeProvider.dylib.
    return std::filesystem::path(info.dli_fname).parent_path().parent_path();
}

bool prepareNodeArguments(const ValidatedRequest& request,
                          std::vector<std::string>& storage,
                          std::string& error) {
    storage = request.arguments;
    storage.reserve(storage.size() + 2);
    if (storage.empty()) {
        error = "Node.js invocation has no argv[0]";
        return false;
    }

    const std::string command = commandName(storage.front());
    if (command != "npm" && command != "npx") return true;
    const auto root = packageRoot();
    if (root.empty()) {
        error = "cannot resolve Node.js runtime package root";
        return false;
    }
    const auto cli = root / "Resources" / "npm" / "bin" /
        (command == "npm" ? "npm-cli.js" : "npx-cli.js");
    std::error_code ec;
    if (!std::filesystem::is_regular_file(cli, ec) || ec) {
        error = "bundled " + command + " CLI is missing";
        return false;
    }

    std::vector<std::string> rewritten;
    rewritten.reserve(storage.size() + 1);
    rewritten.emplace_back("node");
    rewritten.push_back(cli.string());
    for (size_t index = 1; index < storage.size(); ++index) rewritten.push_back(std::move(storage[index]));
    storage = std::move(rewritten);
    return true;
}

int runNode(const MosaicRuntimeRequestV1* request, const MosaicRuntimeHostV1* host) {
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
    std::string argumentError;
    if (!prepareNodeArguments(validated, storage, argumentError)) {
        const std::string message = "mosaic-node: " + argumentError + "\n";
        host->write_output(host->context, MOSAIC_PROVIDER_STDERR_V1,
                           message.data(), message.size());
        stdio.stop();
        host->set_invocation_context(host->context, nullptr);
        activeInvocation.store(nullptr);
        return 126;
    }
    std::vector<char*> argv;
    argv.reserve(storage.size() + 1);
    for (auto& value : storage) argv.push_back(value.data());
    argv.push_back(nullptr);
    const int result = node_start(static_cast<int>(storage.size()), argv.data());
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
