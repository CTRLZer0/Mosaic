/*
 * Mosaic — native execution provider.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: native executable-memory capability on macOS and the simulator.
 * Changelog:
 * - 2026-08-28: invalidate per-process authorization when the provider is prepared again.
 */
#include <mosaic/exec/NativeJITProvider.h>

#include <TargetConditionals.h>
#include <unistd.h>

#include <limits>

namespace mosaic::exec {

bool NativeJITProvider::isAvailable() {
#if TARGET_OS_OSX || TARGET_OS_SIMULATOR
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

bool NativeJITProvider::enableForProcess(pid_t targetPID) {
    if (!prepared_) {
        enabled_ = false;
        return false;
    }
    const pid_t currentProcess = getpid();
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
