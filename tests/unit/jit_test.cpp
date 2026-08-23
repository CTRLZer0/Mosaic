#include <cassert>
#include <iostream>
#include <string>

#include <mosaic/exec/JITActivationState.h>
#include <mosaic/jit/Entitlements.h>
#include <mosaic/jit/JITCoordinator.h>
#include <mosaic/jit/PairingStore.h>

using namespace mosaic;
using mosaic::exec::JITActivationError;
using mosaic::exec::JITActivationState;
using Outcome = jit::BackendOutcome;

namespace {

class ScriptedBackend final : public jit::JITBackend {
public:
    Outcome prepareDevice(const std::string& pairingFilePath) override {
        return prepare;
    }

    Outcome enableForProcess(pid_t targetPID, const std::string& pairingFilePath) override {
        return enable;
    }

    Outcome prepare;
    Outcome enable;
};

}  // namespace

int main() {
    const std::string kPairing = "/tmp/fake-pairing.plist";

    ScriptedBackend backend;
    jit::JITCoordinator coordinator(backend);

    assert(coordinator.state() == JITActivationState::Unavailable);
    assert(coordinator.lastError() == JITActivationError::None);

    backend.prepare = {JITActivationState::Unavailable, JITActivationError::TunnelUnavailable};
    assert(!coordinator.prepareDevice(kPairing));
    assert(coordinator.lastError() == JITActivationError::TunnelUnavailable);
    assert(coordinator.state() == JITActivationState::NeedsPairing);

    backend.prepare = {JITActivationState::NeedsDDI, JITActivationError::DDIMountFailure};
    assert(!coordinator.prepareDevice(kPairing));
    assert(coordinator.lastError() == JITActivationError::DDIMountFailure);

    backend.prepare = {JITActivationState::Ready, JITActivationError::None};
    assert(coordinator.prepareDevice(kPairing));
    assert(coordinator.state() == JITActivationState::Ready);

    backend.enable = {JITActivationState::Ready, JITActivationError::TargetNotDebuggable};
    assert(!coordinator.enableForProcess(42, kPairing));
    assert(coordinator.lastError() == JITActivationError::TargetNotDebuggable);
    assert(coordinator.state() == JITActivationState::Ready);

    backend.enable = {JITActivationState::Enabled, JITActivationError::None};
    assert(coordinator.enableForProcess(42, kPairing));
    assert(coordinator.state() == JITActivationState::Enabled);
    assert(coordinator.lastError() == JITActivationError::None);

    coordinator.reset();
    assert(coordinator.state() == JITActivationState::Unavailable);

    jit::NullJITBackend nullBackend;
    jit::JITCoordinator nullCoordinator(nullBackend);
    assert(nullCoordinator.prepareDevice(kPairing) == false);

    assert(!PairingStore::isPairingReadable("/nonexistent/pairingFile.plist"));
    assert(PairingStore::defaultPairingFilePath().find("pairingFile.plist") != std::string::npos);

    assert(jit::isOSVersionSupported(17));
    assert(jit::isOSVersionSupported(27));
    assert(!jit::isOSVersionSupported(16));

    std::cout << "mosaic jit test passed" << std::endl;
    return 0;
}
