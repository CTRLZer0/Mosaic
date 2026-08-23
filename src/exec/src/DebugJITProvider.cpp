#include <mosaic/exec/DebugJITProvider.h>

#include <mosaic/exec/ScriptedRegions.h>

#include <limits>

#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <TargetConditionals.h>
#include <unistd.h>

extern "C" {
void* SecTaskCreateFromSelf(CFAllocatorRef allocator);
CFTypeRef SecTaskCopyValueForEntitlement(void* task, CFStringRef entitlement, CFErrorRef* error);
}
#else
#include <unistd.h>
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
    prepared_ = isAvailable();
    return prepared_;
}

bool DebugJITProvider::enableForProcess(pid_t targetPID) {
    if (activationHook_) {
        enabled_ = prepared_ && activationHook_(targetPID);
    } else {
        const pid_t currentProcess = getpid();
        enabled_ = prepared_ && (targetPID == 0 || targetPID == currentProcess);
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
