#include <mosaic/exec/NativeJITProvider.h>

namespace mosaic::exec {

bool NativeJITProvider::isAvailable() {
    return false;
}

bool NativeJITProvider::prepare() {
    return false;
}

bool NativeJITProvider::enableForProcess(pid_t targetPID) {
    return false;
}

JITCapabilities NativeJITProvider::capabilities() {
    return {};
}

}  // namespace mosaic::exec
