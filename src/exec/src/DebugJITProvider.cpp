/*
 * Mosaic — debug JIT execution provider.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: externally activated device JIT capability provider.
 * Changelog:
 * - 2026-08-28: invalidate prior executable-memory authorization on prepare.
 */
#include <mosaic/exec/DebugJITProvider.h>

#include <mosaic/exec/ScriptedRegions.h>

#include <limits>

#include <mosaic/platform/Process.h>

#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <TargetConditionals.h>

extern "C" {
void* SecTaskCreateFromSelf(CFAllocatorRef allocator);
CFTypeRef SecTaskCopyValueForEntitlement(void* task, CFStringRef entitlement, CFErrorRef* error);
}
#endif

namespace mosaic::exec {

namespace {

bool hostSupportsExternalJITActivation() {
#if defined(__APPLE__) && !TARGET_OS_SIMULATOR && !TARGET_OS_OSX
    void* task = SecTaskCreateFromSelf(nullptr);
    if (!task) {
        return false;
    }
    CFTypeRef value = SecTaskCopyValueForEntitlement(task, CFSTR("get-task-allow"), nullptr);
    const bool result = value && CFEqual(value, kCFBooleanTrue);
    if (value) {
        CFRelease(value);
    }
    CFRelease(task);
    return result;
#else
    return false;
#endif
}

bool runningOnPhysicalDevice() {
#if defined(__APPLE__) && !TARGET_OS_SIMULATOR && !TARGET_OS_OSX
    return true;
#else
    return false;
#endif
}

}  // namespace

DebugJITProvider::DebugJITProvider(ActivationHook activationHook)
    : activationHook_(std::move(activationHook)) {}

void DebugJITProvider::setScriptedRegionsEnabled(bool enabled) {
    scriptedRegionsEnabled_ = enabled;
}

bool DebugJITProvider::isAvailable() {
    if (activationHook_) {
        return true;
    }
    return hostSupportsExternalJITActivation();
}

bool DebugJITProvider::prepare() {
    // Preparation and per-process activation are separate lifecycle stages.
    // Re-preparing must never inherit a previous process' executable-memory
    // authorization, even when the provider itself remains available.
    enabled_ = false;
    setScriptedRegionsActive(false);
    prepared_ = isAvailable();
    return prepared_;
}

bool DebugJITProvider::enableForProcess(mosaic::platform::ProcessId targetPID) {
    if (!prepared_) {
        enabled_ = false;
        setScriptedRegionsActive(false);
        return false;
    }

    if (activationHook_) {
        enabled_ = activationHook_(targetPID);
    } else {
        const mosaic::platform::ProcessId currentProcess = mosaic::platform::currentProcessId();
        enabled_ = targetPID == 0 || targetPID == currentProcess;
    }
    setScriptedRegionsActive(enabled_);
    return enabled_;
}

JITCapabilities DebugJITProvider::capabilities() {
    JITCapabilities capabilities;
    capabilities.jitEnabled = enabled_;
    capabilities.supportsPIDAttach = enabled_;
    capabilities.scriptedRegions = enabled_ && scriptedRegionsEnabled_ && runningOnPhysicalDevice();
    capabilities.maxTranslatedCodeCacheBytes =
        enabled_ ? std::numeric_limits<uint64_t>::max() : 0;
    return capabilities;
}

}  // namespace mosaic::exec
