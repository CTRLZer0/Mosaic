#pragma once

#include <string>

#include <mosaic/core/Status.h>

namespace mosaic::process {

enum class ProcessState {
    NotStarted,
    Starting,
    Running,
    Suspended,
    Terminated,
};

class VirtualProcess {
public:
    core::Status spawn(const std::string& appBundlePath);
    void terminate();

    ProcessState state() const { return state_; }
    const std::string& appBundlePath() const { return appBundlePath_; }

private:
    std::string appBundlePath_;
    ProcessState state_ = ProcessState::NotStarted;
};

}  // namespace mosaic::process
