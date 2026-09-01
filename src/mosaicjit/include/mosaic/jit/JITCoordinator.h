#pragma once

#include <sys/types.h>

#include <mosaic/exec/JITActivationState.h>
#include <mosaic/jit/JITBackend.h>

namespace mosaic::jit {

class JITCoordinator {
public:
    explicit JITCoordinator(JITBackend& backend);

    void reset();

    bool prepareDevice(const std::string& pairingFilePath);
    bool enableForProcess(pid_t targetPID, const std::string& pairingFilePath);

    exec::JITActivationState state() const { return state_; }
    exec::JITActivationError lastError() const { return error_; }

private:
    JITBackend& backend_;
    exec::JITActivationState state_ = exec::JITActivationState::Unavailable;
    exec::JITActivationError error_ = exec::JITActivationError::None;
};

}  // namespace mosaic::jit
