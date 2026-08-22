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
    prepared_ = isAvailable();
    return prepared_;
}

bool NativeJITProvider::enableForProcess(pid_t targetPID) {
    const pid_t currentProcess = getpid();
    enabled_ = prepared_ && (targetPID == 0 || targetPID == currentProcess);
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
