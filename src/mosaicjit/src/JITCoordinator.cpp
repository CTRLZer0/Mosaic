#include <mosaic/jit/JITCoordinator.h>

namespace mosaic::jit {

JITCoordinator::JITCoordinator(JITBackend& backend) : backend_(backend) {}

void JITCoordinator::reset() {
    state_ = exec::JITActivationState::Unavailable;
    error_ = exec::JITActivationError::None;
}

bool JITCoordinator::prepareDevice(const std::string& pairingFilePath) {
    state_ = exec::JITActivationState::NeedsDDI;
    const BackendOutcome outcome = backend_.prepareDevice(pairingFilePath);
    if (outcome.error != exec::JITActivationError::None || outcome.state != exec::JITActivationState::Ready) {
        error_ = outcome.error;
        state_ = exec::JITActivationState::NeedsPairing;
        return false;
    }
    state_ = exec::JITActivationState::Ready;
    error_ = exec::JITActivationError::None;
    return true;
}

bool JITCoordinator::enableForProcess(pid_t targetPID, const std::string& pairingFilePath) {
    if (state_ != exec::JITActivationState::Ready && state_ != exec::JITActivationState::Enabled) {
        error_ = exec::JITActivationError::ProviderFailure;
        return false;
    }
    state_ = exec::JITActivationState::Attaching;
    const BackendOutcome outcome = backend_.enableForProcess(targetPID, pairingFilePath);
    if (outcome.error != exec::JITActivationError::None || outcome.state != exec::JITActivationState::Enabled) {
        error_ = outcome.error == exec::JITActivationError::None
                     ? exec::JITActivationError::AttachFailure
                     : outcome.error;
        state_ = exec::JITActivationState::Ready;
        return false;
    }
    state_ = exec::JITActivationState::Enabled;
    error_ = exec::JITActivationError::None;
    return true;
}

}  // namespace mosaic::jit
