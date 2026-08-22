#include <mosaic/exec/DebugJITProvider.h>

namespace mosaic::exec {

bool DebugJITProvider::isAvailable() {
    return false;
}

bool DebugJITProvider::prepare() {
    return false;
}

bool DebugJITProvider::enableForProcess(pid_t targetPID) {
    return false;
}

JITCapabilities DebugJITProvider::capabilities() {
    return {};
}

}  // namespace mosaic::exec
