/*
 * Mosaic — generic Darwin ARM64 CLI provider.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Runs packaged macOS ARM64 command-line tools transformed and signed
 *         by Mosaic, allowing compilers and toolchains without bespoke adapters.
 * Changelog:
 * - 2026-08-30: return from packaged tools that call libc exit instead of
 *               terminating the Mosaic host process.
 * - 2026-08-29: expose per-command executable identity to nested tool discovery.
 * - 2026-08-29: initial provider.
 */
#include <mosaic/runtime/RuntimeProviderABI.h>
#include "../common/MosaicProviderStdio.h"

#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>

#include <atomic>
#include <array>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#ifndef MOSAIC_GENERIC_PACKAGE_ID
#define MOSAIC_GENERIC_PACKAGE_ID "org.mosaic.tool.generic"
#endif
#ifndef MOSAIC_GENERIC_PACKAGE_VERSION
#define MOSAIC_GENERIC_PACKAGE_VERSION "0.0.0"
#endif

#ifndef MOSAIC_GENERIC_SYNCHRONOUS_TOOLS
#define MOSAIC_GENERIC_SYNCHRONOUS_TOOLS 0
#endif

namespace {
using namespace mosaic::runtime::provider;
using ToolMain = int (*)(int, char**);
std::atomic<InvocationState*> activeInvocation{nullptr};

// Opt in only for audited synchronous utilities: their main() leaves no worker
// threads or callbacks running. Reloading gives each invocation fresh C globals
// (e.g. awk's input cursor). General CLI runtimes must keep their image loaded.
class ToolImage {
public:
    explicit ToolImage(const std::filesystem::path& path) : path_(path.string()) {
        if constexpr (MOSAIC_GENERIC_SYNCHRONOUS_TOOLS) {
            for (int signal = 1; signal < NSIG; ++signal)
                valid_[signal] = sigaction(signal, nullptr, &signals_[signal]) == 0;
        }
        handle = dlopen(path_.c_str(), RTLD_NOW | RTLD_LOCAL);
    }
    ~ToolImage() {
        if constexpr (MOSAIC_GENERIC_SYNCHRONOUS_TOOLS) {
            if (handle == nullptr) return;
            // A utility may install a handler whose code is about to disappear.
            // Restore only handlers owned by this image, not unrelated handlers.
            for (int signal = 1; signal < NSIG; ++signal) {
                struct sigaction current{};
                if (!valid_[signal] || sigaction(signal, nullptr, &current) != 0) continue;
                const void* handler = current.sa_flags & SA_SIGINFO
                    ? reinterpret_cast<const void*>(current.sa_sigaction)
                    : reinterpret_cast<const void*>(current.sa_handler);
                Dl_info info{};
                if (handler != nullptr && dladdr(handler, &info) &&
                    info.dli_fname != nullptr && path_ == info.dli_fname)
                    sigaction(signal, &signals_[signal], nullptr);
            }
            dlclose(handle);
        }
    }
    void* handle = nullptr;
private:
    std::string path_;
    std::array<struct sigaction, NSIG> signals_{};
    std::array<bool, NSIG> valid_{};
};

std::filesystem::path packageRoot() {
    Dl_info info{};
    if (dladdr(reinterpret_cast<const void*>(&packageRoot), &info) == 0 || info.dli_fname == nullptr) return {};
    return std::filesystem::path(info.dli_fname).parent_path().parent_path();
}

bool pathPrefix(std::string_view path, std::string_view prefix) {
    return path == prefix || (path.size() > prefix.size() &&
        path.compare(0, prefix.size(), prefix) == 0 && path[prefix.size()] == '/');
}

bool nativeAbsolutePath(std::string_view path) {
    static constexpr std::string_view prefixes[] = {
        "/System", "/usr/lib", "/dev", "/etc", "/private/etc", "/var/run",
    };
    for (const auto prefix : prefixes) if (pathPrefix(path, prefix)) return true;
    return false;
}

std::string hostPathArgument(std::string_view value) {
    if (value.empty() || value.front() != '/' || nativeAbsolutePath(value))
        return std::string(value);
    const char* rootValue = getenv("MOSAIC_CLI_ROOT");
    if (rootValue == nullptr || rootValue[0] != '/') return std::string(value);
    const std::filesystem::path root = std::filesystem::path(rootValue).lexically_normal();
    const std::filesystem::path requested = std::filesystem::path(value).lexically_normal();
    const std::string rootString = root.string();
    const std::string requestedString = requested.string();
    if (pathPrefix(requestedString, rootString)) return requestedString;
    return (root / requested.relative_path()).lexically_normal().string();
}

std::string commandName(std::string_view command) {
    const size_t slash = command.find_last_of('/');
    if (slash != std::string_view::npos) command.remove_prefix(slash + 1);
    if (command.empty()) return {};
    for (unsigned char c : command) {
        if (!(std::isalnum(c) || c == '.' || c == '_' || c == '+' || c == '-')) return {};
    }
    return std::string(command);
}

uint64_t entryOffset(const mach_header_64* header) {
    if (header == nullptr || header->magic != MH_MAGIC_64) return 0;
    const uint8_t* cursor = reinterpret_cast<const uint8_t*>(header) + sizeof(*header);
    for (uint32_t index = 0; index < header->ncmds; ++index) {
        const auto* command = reinterpret_cast<const load_command*>(cursor);
        if (command->cmdsize < sizeof(load_command)) return 0;
        if (command->cmd == LC_MAIN && command->cmdsize >= sizeof(entry_point_command))
            return reinterpret_cast<const entry_point_command*>(command)->entryoff;
        cursor += command->cmdsize;
    }
    return 0;
}

ToolMain findEntry(void* handle, const std::filesystem::path& payload) {
    if (handle == nullptr) return nullptr;
    if (void* symbol = dlsym(handle, "main")) return reinterpret_cast<ToolMain>(symbol);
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
        if (offset != 0)
            return reinterpret_cast<ToolMain>(reinterpret_cast<uintptr_t>(header) + offset);
    }
    return nullptr;
}

class EnvironmentRestore {
public:
    EnvironmentRestore(const char* key, std::string value) : key_(key) {
        if (const char* previous = getenv(key); previous != nullptr) {
            hadValue_ = true;
            previous_ = previous;
        }
        setenv(key_, value.c_str(), 1);
    }
    ~EnvironmentRestore() {
        if (hadValue_) setenv(key_, previous_.c_str(), 1);
        else unsetenv(key_);
    }
private:
    const char* key_;
    bool hadValue_ = false;
    std::string previous_;
};

int runTool(const MosaicRuntimeRequestV1* request, const MosaicRuntimeHostV1* host) {
    if (request == nullptr || request->argc <= 0 || request->argv == nullptr ||
        host == nullptr || host->abi_version != MOSAIC_RUNTIME_PROVIDER_ABI_V1) return 126;
    InvocationState state;
    InvocationState* expected = nullptr;
    if (!activeInvocation.compare_exchange_strong(expected, &state)) return 125;
    struct InvocationScope {
        const MosaicRuntimeHostV1* host;
        ~InvocationScope() {
            host->set_invocation_context(host->context, nullptr);
            activeInvocation.store(nullptr);
        }
    } invocationScope{host};
    host->set_invocation_context(host->context, &state);
    applyEnvironment(request);

    const std::string command = commandName(request->argv[0]);
    const std::filesystem::path root = packageRoot();
    const std::filesystem::path payload = root / "bin" / command;
    std::error_code ec;
    const auto canonicalRoot = std::filesystem::weakly_canonical(root, ec);
    const auto canonicalBin = std::filesystem::weakly_canonical(canonicalRoot / "bin", ec);
    const auto canonicalPayload = std::filesystem::weakly_canonical(payload, ec);
    if (command.empty() || ec || canonicalRoot.empty() || canonicalBin.empty() ||
        canonicalPayload.parent_path() != canonicalBin) {
        return 127;
    }

    ToolImage image(canonicalPayload);
    ToolMain entry = findEntry(image.handle, canonicalPayload);
    if (entry == nullptr) {
        const char* reason = dlerror();
        const std::string message = std::string("mosaic-tool: cannot load ") + command +
            (reason != nullptr ? std::string(": ") + reason : std::string()) + "\n";
        host->write_output(host->context, MOSAIC_PROVIDER_STDERR_V1, message.data(), message.size());
        return 126;
    }

    const std::string packageBin = canonicalBin.string();
    const char* currentPath = getenv("PATH");
    EnvironmentRestore executableIdentity("MOSAIC_GUEST_EXECUTABLE_PATH", canonicalPayload.string());
    EnvironmentRestore packageIdentity("MOSAIC_TOOL_PACKAGE_ROOT", canonicalRoot.string());
    EnvironmentRestore pathScope("PATH", packageBin + ":" +
        (currentPath != nullptr ? currentPath : ""));

    StdioBridge stdio(host);
    if (!stdio.start(&state)) {
        return 126;
    }
    std::vector<std::string> storage;
    auto argv = mutableArgv(request, storage);
    // Preserve normal exec semantics at the CLI boundary: multicall binaries
    // (Toybox/BusyBox) and compiler drivers dispatch from the invoked command
    // name, not from Mosaic's private native package path. Feeding the staged
    // absolute payload path as argv[0] makes Toybox interpret the whole path as
    // an applet name (for example .../bin/tr) and fail with exit 127.
    storage[0] = command;
    for (size_t index = 1; index < storage.size(); ++index)
        storage[index] = hostPathArgument(storage[index]);
    argv.clear();
    for (auto& value : storage) argv.push_back(value.data());
    argv.push_back(nullptr);
    struct ToolCall {
        ToolMain entry;
        int argc;
        char** argv;
    } call{entry, static_cast<int>(storage.size()), argv.data()};
    const int result = runCatchingProcessExit([](void* context) -> int {
        auto* tool = static_cast<ToolCall*>(context);
        return tool->entry(tool->argc, tool->argv);
    }, &call);
    stdio.stop();
    return result;
}

void stopTool(void* context) {
    auto* state = static_cast<InvocationState*>(context);
    if (state != nullptr) state->stopRequested.store(true);
}

const MosaicRuntimeProviderV1 provider{
    MOSAIC_RUNTIME_PROVIDER_ABI_V1,
    MOSAIC_GENERIC_PACKAGE_ID,
    MOSAIC_GENERIC_PACKAGE_VERSION,
    (1ull << 0) | (1ull << 1) | (1ull << 2) | (1ull << 3) | (1ull << 4),
    runTool,
    stopTool,
};
}  // namespace

extern "C" const MosaicRuntimeProviderV1* mosaic_runtime_provider_v1(void) {
    return &provider;
}
