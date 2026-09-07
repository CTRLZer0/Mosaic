/*
 * Mosaic — isolated synthetic runtime guest.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Minimal runner entry that maps generation-bound terminal I/O, loads
 *         one packaged RuntimeProviderABI v1 dylib and executes it in the slot.
 * Changelog:
 * - 2026-08-29: keep cwd storage alive and reserve broker tail for host RPC.
 * - 2026-08-29: initial runtime guest host.
 */
#include <mosaic/core/RuntimeIORing.h>
#include <mosaic/runtime/RuntimeProviderABI.h>

#include <dlfcn.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>

extern char** environ;

namespace {

struct RuntimeGuestContext {
    MosaicRuntimeIORing* ring = nullptr;
    int ringFD = -1;
    int outputFD = -1;
    int errorFD = -1;
    void* invocationContext = nullptr;
};

bool safeRequestKey(const char* key) {
    if (key == nullptr || *key == '\0') return false;
    for (const unsigned char* cursor = reinterpret_cast<const unsigned char*>(key); *cursor; ++cursor) {
        if (!(std::isalnum(*cursor) || *cursor == '.' || *cursor == '_' || *cursor == '-')) return false;
    }
    return true;
}

bool safeRelativePath(const char* path) {
    if (path == nullptr || *path == '\0' || path[0] == '/') return false;
    std::filesystem::path value(path);
    for (const auto& component : value) {
        if (component == "..") return false;
    }
    return true;
}

bool pathWithin(const std::filesystem::path& root, const std::filesystem::path& child) {
    auto left = root.begin();
    auto right = child.begin();
    for (; left != root.end(); ++left, ++right) {
        if (right == child.end() || *left != *right) return false;
    }
    return true;
}

size_t hostReadStdin(void* opaque, void* buffer, size_t capacity) {
    auto* context = static_cast<RuntimeGuestContext*>(opaque);
    return context != nullptr && context->ring != nullptr
        ? mosaic_runtime_io_read_stdin(context->ring, buffer, capacity) : 0;
}

int hostStdinClosed(void* opaque) {
    auto* context = static_cast<RuntimeGuestContext*>(opaque);
    return context == nullptr || context->ring == nullptr ||
        mosaic_runtime_io_stdin_closed(context->ring) ? 1 : 0;
}

int hostWriteOutput(void* opaque, MosaicProviderStreamV1 stream,
                    const void* bytes, size_t length) {
    auto* context = static_cast<RuntimeGuestContext*>(opaque);
    if (context == nullptr || (length != 0 && bytes == nullptr)) return -1;
    const int fd = stream == MOSAIC_PROVIDER_STDERR_V1 ? context->errorFD : context->outputFD;
    if (fd < 0) return -1;
    const unsigned char* cursor = static_cast<const unsigned char*>(bytes);
    size_t offset = 0;
    while (offset < length) {
        const ssize_t written = write(fd, cursor + offset, length - offset);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) return -1;
        offset += static_cast<size_t>(written);
    }
    return 0;
}

size_t hostTakeSignals(void* opaque, MosaicProviderSignalV1* signals, size_t capacity) {
    auto* context = static_cast<RuntimeGuestContext*>(opaque);
    if (context == nullptr || context->ring == nullptr || signals == nullptr) return 0;
    size_t count = 0;
    while (count < capacity) {
        MosaicRuntimeIOSignal signal{};
        if (!mosaic_runtime_io_take_signal(context->ring, &signal)) break;
        switch (signal) {
            case MOSAIC_RUNTIME_IO_SIGNAL_INTERRUPT: signals[count++] = MOSAIC_PROVIDER_INTERRUPT_V1; break;
            case MOSAIC_RUNTIME_IO_SIGNAL_TERMINATE: signals[count++] = MOSAIC_PROVIDER_TERMINATE_V1; break;
            case MOSAIC_RUNTIME_IO_SIGNAL_QUIT: signals[count++] = MOSAIC_PROVIDER_QUIT_V1; break;
            case MOSAIC_RUNTIME_IO_SIGNAL_HANGUP: signals[count++] = MOSAIC_PROVIDER_HANGUP_V1; break;
            default: break;
        }
    }
    return count;
}

int hostTerminalSize(void* opaque, uint16_t* columns, uint16_t* rows,
                     uint16_t* pixelWidth, uint16_t* pixelHeight, uint64_t* generation) {
    auto* context = static_cast<RuntimeGuestContext*>(opaque);
    if (context == nullptr || context->ring == nullptr || generation == nullptr) return -1;
    *generation = mosaic_runtime_io_terminal_size(
        context->ring, columns, rows, pixelWidth, pixelHeight);
    return 0;
}

void hostSetInvocationContext(void* opaque, void* invocationContext) {
    auto* context = static_cast<RuntimeGuestContext*>(opaque);
    if (context != nullptr) context->invocationContext = invocationContext;
}

bool mapRuntimeRing(RuntimeGuestContext& context, const char* appGroupPath, const char* requestKey) {
    if (appGroupPath == nullptr || !safeRequestKey(requestKey)) return false;
    const std::filesystem::path root = std::filesystem::path(appGroupPath) / "MosaicRunner" / "runtime-io";
    const std::filesystem::path path = root / (std::string(requestKey) + ".ring");
    context.ringFD = open(path.c_str(), O_RDWR | O_NOFOLLOW | O_CLOEXEC);
    if (context.ringFD < 0) return false;
    struct stat status{};
    if (fstat(context.ringFD, &status) != 0 || !S_ISREG(status.st_mode) ||
        static_cast<size_t>(status.st_size) != mosaic_runtime_io_ring_bytes()) return false;
    void* mapping = mmap(nullptr, mosaic_runtime_io_ring_bytes(), PROT_READ | PROT_WRITE,
                         MAP_SHARED, context.ringFD, 0);
    if (mapping == MAP_FAILED) return false;
    context.ring = static_cast<MosaicRuntimeIORing*>(mapping);
    return mosaic_runtime_io_ring_is_valid(context.ring) != 0;
}

void cleanup(RuntimeGuestContext& context) {
    if (context.ring != nullptr) {
        munmap(context.ring, mosaic_runtime_io_ring_bytes());
        context.ring = nullptr;
    }
    if (context.ringFD >= 0) close(context.ringFD);
    if (context.outputFD >= 0) close(context.outputFD);
    if (context.errorFD >= 0) close(context.errorFD);
}

}  // namespace

int main(int argc, char** argv) {
    const char* bundlePath = getenv("MOSAIC_GUEST_BUNDLE_PATH");
    const char* appGroupPath = getenv("MOSAIC_RUNNER_APP_GROUP_PATH");
    const char* requestKey = getenv("MOSAIC_GUEST_FRAME_KEY");
    const char* providerEntry = getenv("MOSAIC_RUNTIME_PROVIDER_ENTRY");
    if (bundlePath == nullptr || !safeRelativePath(providerEntry)) {
        std::fprintf(stderr, "[MosaicRuntimeGuest] missing/invalid runtime provider metadata\n");
        return 126;
    }

    std::error_code ec;
    const auto runtimeRoot = std::filesystem::weakly_canonical(
        std::filesystem::path(bundlePath) / "Contents" / "Resources" / "Runtime", ec);
    const auto providerPath = std::filesystem::weakly_canonical(runtimeRoot / providerEntry, ec);
    if (ec || runtimeRoot.empty() || providerPath.empty() || !pathWithin(runtimeRoot, providerPath)) {
        std::fprintf(stderr, "[MosaicRuntimeGuest] provider escapes runtime package\n");
        return 126;
    }

    RuntimeGuestContext context;
    context.outputFD = dup(STDOUT_FILENO);
    context.errorFD = dup(STDERR_FILENO);
    const bool outputNoSigPipe = context.outputFD >= 0 &&
        fcntl(context.outputFD, F_SETNOSIGPIPE, 1) == 0;
    const bool errorNoSigPipe = context.errorFD >= 0 &&
        fcntl(context.errorFD, F_SETNOSIGPIPE, 1) == 0;
    if (!outputNoSigPipe || !errorNoSigPipe ||
        !mapRuntimeRing(context, appGroupPath, requestKey)) {
        std::fprintf(stderr, "[MosaicRuntimeGuest] runtime I/O transport unavailable\n");
        cleanup(context);
        return 126;
    }

    void* handle = dlopen(providerPath.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (handle == nullptr) {
        std::fprintf(stderr, "[MosaicRuntimeGuest] dlopen provider: %s\n", dlerror());
        cleanup(context);
        return 126;
    }
    auto query = reinterpret_cast<MosaicRuntimeProviderQueryV1>(
        dlsym(handle, "mosaic_runtime_provider_v1"));
    const MosaicRuntimeProviderV1* provider = query != nullptr ? query() : nullptr;
    if (provider == nullptr || provider->abi_version != MOSAIC_RUNTIME_PROVIDER_ABI_V1 ||
        provider->run == nullptr) {
        std::fprintf(stderr, "[MosaicRuntimeGuest] provider ABI mismatch\n");
        dlclose(handle);
        cleanup(context);
        return 126;
    }

    MosaicRuntimeHostV1 host{
        MOSAIC_RUNTIME_PROVIDER_ABI_V1,
        &context,
        hostReadStdin,
        hostStdinClosed,
        hostWriteOutput,
        hostTakeSignals,
        hostTerminalSize,
        hostSetInvocationContext,
        nullptr,  // Filled by the runner command-RPC bridge once attached.
    };
    const std::string cwd = std::filesystem::current_path().string();
    MosaicRuntimeRequestV1 request{
        argc,
        const_cast<const char* const*>(argv),
        cwd.c_str(),
        const_cast<const char* const*>(environ),
        1,
    };
    const int result = provider->run(&request, &host);
    dlclose(handle);
    cleanup(context);
    return result;
}
