/*
 * Mosaic — native execution provider.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: native executable-memory capability on macOS, Mac Catalyst, the
 *         simulator, and same-ISA Windows/Linux ARM64 hosts.
 * Changelog:
 * - 2026-09-08: enable Native JIT on Windows/Linux aarch64 without forking
 *               the provider class.
 * - 2026-08-28: invalidate per-process authorization when the provider is prepared again.
 */
#include <mosaic/exec/NativeJITProvider.h>

#include <mosaic/platform/Process.h>

#include <limits>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

namespace mosaic::exec {

bool NativeJITProvider::isAvailable() {
#if defined(__APPLE__)
#if TARGET_OS_OSX || TARGET_OS_SIMULATOR || TARGET_OS_MACCATALYST
    return true;
#else
    return false;
#endif
#elif defined(__aarch64__) || defined(_M_ARM64)
    return true;
#else
    return false;
#endif
}

bool NativeJITProvider::prepare() {
    enabled_ = false;
    prepared_ = isAvailable();
    return prepared_;
}

bool NativeJITProvider::enableForProcess(mosaic::platform::ProcessId targetPID) {
    if (!prepared_) {
        enabled_ = false;
        return false;
    }
    const mosaic::platform::ProcessId currentProcess = mosaic::platform::currentProcessId();
    enabled_ = targetPID == 0 || targetPID == currentProcess;
    return enabled_;
}

JITCapabilities NativeJITProvider::capabilities() {
    JITCapabilities capabilities;
    capabilities.jitEnabled = enabled_;
    capabilities.maxTranslatedCodeCacheBytes =
        enabled_ ? std::numeric_limits<uint64_t>::max() : 0;
    return capabilities;
}

}  // namespace mosaic::exec
