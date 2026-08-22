#include <mosaic/exec/DebugJITProvider.h>

#include <utility>

namespace mosaic::exec {

DebugJITProvider::DebugJITProvider(ActivationHandler activationHandler)
    : activationHandler_(std::move(activationHandler)) {}

bool DebugJITProvider::isAvailable() {
    return static_cast<bool>(activationHandler_);
}

bool DebugJITProvider::prepare() {
    prepared_ = isAvailable();
    return prepared_;
}

bool DebugJITProvider::enableForProcess(pid_t targetPID) {
    if (!prepared_ || targetPID <= 0) {
        return false;
    }
    enabled_ = activationHandler_(targetPID);
    return enabled_;
}

JITCapabilities DebugJITProvider::capabilities() {
    JITCapabilities capabilities;
    capabilities.jitEnabled = enabled_;
    capabilities.supportsPIDAttach = isAvailable();
    return capabilities;
}

}  // namespace mosaic::exec
