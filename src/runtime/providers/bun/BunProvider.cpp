/*
 * Mosaic — Bun runtime provider.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: ABI-v1 loader for an official Bun Darwin ARM64 payload transformed
 *         and signed by Mosaic into an in-process loadable image.
 * Changelog:
 * - 2026-08-29: load the packaged Bun LC_MAIN instead of requiring an iOS Bun fork.
 * - 2026-08-29: initial provider.
 */
#include <mosaic/runtime/RuntimeProviderABI.h>
#include "../common/MosaicProviderStdio.h"

#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>

#include <atomic>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#ifndef MOSAIC_BUN_RUNTIME_VERSION
#define MOSAIC_BUN_RUNTIME_VERSION "0.0.0"
#endif

namespace {
using namespace mosaic::runtime::provider;
using BunMain = int (*)(int, char**);

std::atomic<InvocationState*> activeInvocation{nullptr};

std::filesystem::path packageRoot() {
    Dl_info info{};
    if (dladdr(reinterpret_cast<const void*>(&packageRoot), &info) == 0 || info.dli_fname == nullptr) return {};
    return std::filesystem::path(info.dli_fname).parent_path().parent_path();
}

uint64_t entryOffset(const mach_header_64* header) {
    if (header == nullptr || header->magic != MH_MAGIC_64) return 0;
    const uint8_t* cursor = reinterpret_cast<const uint8_t*>(header) + sizeof(*header);
    for (uint32_t index = 0; index < header->ncmds; ++index) {
        const auto* command = reinterpret_cast<const load_command*>(cursor);
        if (command->cmd == LC_MAIN && command->cmdsize >= sizeof(entry_point_command)) {
            return reinterpret_cast<const entry_point_command*>(command)->entryoff;
        }
        if (command->cmdsize < sizeof(load_command)) return 0;
        cursor += command->cmdsize;
    }
    return 0;
}

BunMain findBunEntry(void* handle, const std::filesystem::path& payload) {
    if (handle == nullptr) return nullptr;
    if (void* symbol = dlsym(handle, "main")) return reinterpret_cast<BunMain>(symbol);
    std::error_code ec;
    const auto canonicalPayload = std::filesystem::weakly_canonical(payload, ec);
    if (ec) return nullptr;
    for (uint32_t index = 0; index < _dyld_image_count(); ++index) {
        const char* imageName = _dyld_get_image_name(index);
        if (imageName == nullptr) continue;
        ec.clear();
        const auto candidate = std::filesystem::weakly_canonical(imageName, ec);
        if (ec || candidate != canonicalPayload) continue;
        const auto* header = reinterpret_cast<const mach_header_64*>(_dyld_get_image_header(index));
        const uint64_t offset = entryOffset(header);
        if (offset != 0) {
            return reinterpret_cast<BunMain>(
                reinterpret_cast<uintptr_t>(header) + static_cast<uintptr_t>(offset));
        }
    }
    return nullptr;
}

std::string commandName(std::string_view command) {
    const size_t slash = command.find_last_of('/');
    if (slash != std::string_view::npos) command.remove_prefix(slash + 1);
    return std::string(command);
}

void configureJSCForIOS() {
    // Bun's own JSC option bridge consumes BUN_JSC_* environment variables.
    // Disable executable-memory JIT tiers on iOS unless the deployment has a
    // dedicated policy/provider that explicitly permits them. The native Bun
    // parser, resolver, transpiler, package manager and I/O remain ARM64 code.
    if (getenv("BUN_JSC_useJIT") == nullptr) setenv("BUN_JSC_useJIT", "false", 1);
    if (getenv("BUN_JSC_useBaselineJIT") == nullptr) setenv("BUN_JSC_useBaselineJIT", "false", 1);
    if (getenv("BUN_JSC_useDFGJIT") == nullptr) setenv("BUN_JSC_useDFGJIT", "false", 1);
    if (getenv("BUN_JSC_useFTLJIT") == nullptr) setenv("BUN_JSC_useFTLJIT", "false", 1);
    if (getenv("BUN_JSC_useRegExpJIT") == nullptr) setenv("BUN_JSC_useRegExpJIT", "false", 1);
}

int runBun(const MosaicRuntimeRequestV1* request, const MosaicRuntimeHostV1* host) {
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
    configureJSCForIOS();

    const auto payload = packageRoot() / "Runtime" / "bun";
    void* handle = dlopen(payload.c_str(), RTLD_NOW | RTLD_LOCAL);
    BunMain entry = findBunEntry(handle, payload);
    if (entry == nullptr) {
        const char* reason = dlerror();
        const std::string message = std::string("mosaic-bun: cannot load packaged Bun entry") +
            (reason != nullptr ? std::string(": ") + reason : std::string()) + "\n";
        host->write_output(host->context, MOSAIC_PROVIDER_STDERR_V1, message.data(), message.size());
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
    std::vector<std::string> storage = validated.arguments;
    if (!storage.empty() && commandName(storage.front()) == "bunx") {
        storage.front() = "bun";
        storage.insert(storage.begin() + 1, "x");
    }
    std::vector<char*> argv;
    argv.reserve(storage.size() + 1);
    for (auto& value : storage) argv.push_back(value.data());
    argv.push_back(nullptr);
    const int result = entry(static_cast<int>(storage.size()), argv.data());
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
