#pragma once

#include <mosaic/exec/JITActivationState.h>
#include <string>
#include <sys/types.h>

namespace mosaic::jit {

struct BackendOutcome {
    exec::JITActivationState state = exec::JITActivationState::Unavailable;
    exec::JITActivationError error = exec::JITActivationError::ProviderFailure;
};

class JITBackend {
public:
    virtual ~JITBackend() = default;

    virtual BackendOutcome prepareDevice(const std::string& pairingFilePath) = 0;
    virtual BackendOutcome enableForProcess(pid_t targetPID, const std::string& pairingFilePath) = 0;
};

class NullJITBackend final : public JITBackend {
public:
    BackendOutcome prepareDevice(const std::string& pairingFilePath) override {
        (void)pairingFilePath;
        return {};
    }

    BackendOutcome enableForProcess(pid_t targetPID, const std::string& pairingFilePath) override {
        (void)targetPID;
        (void)pairingFilePath;
        return {};
    }
};

}  // namespace mosaic::jit
