#include <mosaic/process/VirtualProcess.h>

#include <mosaic/core/Log.h>

namespace mosaic::process {

core::Status VirtualProcess::spawn(const std::string& appBundlePath) {
    appBundlePath_ = appBundlePath;
    state_ = ProcessState::Starting;
    core::logMessage(core::LogLevel::Debug, "process", "spawn requested: " + appBundlePath);
    return core::Status::error(core::StatusCode::Unsupported,
                               "virtual process spawning not implemented yet");
}

void VirtualProcess::terminate() {
    state_ = ProcessState::Terminated;
}

}  // namespace mosaic::process
