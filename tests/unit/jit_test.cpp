/*
 * Mosaic — JIT coordination contract tests.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: pairing, DDI and process-attach state-machine regression coverage.
 * Changelog:
 * - 2026-08-28: require backend remediation state to survive coordinator failures.
 */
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
        (void)pairingFilePath;
        return prepare;
    }

    Outcome enableForProcess(pid_t targetPID, const std::string& pairingFilePath) override {
        (void)targetPID;
        (void)pairingFilePath;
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
    assert(coordinator.state() == JITActivationState::Unavailable);

    backend.prepare = {JITActivationState::NeedsPairing, JITActivationError::PairingFailure};
    assert(!coordinator.prepareDevice(kPairing));
    assert(coordinator.lastError() == JITActivationError::PairingFailure);
    assert(coordinator.state() == JITActivationState::NeedsPairing);

    backend.prepare = {JITActivationState::NeedsDDI, JITActivationError::DDIMountFailure};
    assert(!coordinator.prepareDevice(kPairing));
    assert(coordinator.lastError() == JITActivationError::DDIMountFailure);
    assert(coordinator.state() == JITActivationState::NeedsDDI);

    // A backend must not be able to report a transient/success state together
    // with an error. The coordinator normalizes that contradictory state to a
    // stable state callers can act on.
    backend.prepare = {JITActivationState::Enabled, JITActivationError::ProviderFailure};
    assert(!coordinator.prepareDevice(kPairing));
    assert(coordinator.state() == JITActivationState::Unavailable);

    backend.prepare = {JITActivationState::Ready, JITActivationError::None};
    assert(coordinator.prepareDevice(kPairing));
    assert(coordinator.state() == JITActivationState::Ready);

    backend.enable = {JITActivationState::Ready, JITActivationError::TargetNotDebuggable};
    assert(!coordinator.enableForProcess(42, kPairing));
    assert(coordinator.lastError() == JITActivationError::TargetNotDebuggable);
    assert(coordinator.state() == JITActivationState::Ready);

    // Device prerequisites can disappear while attaching. Preserve the
    // backend's remediation state instead of pretending the provider is ready.
    backend.enable = {JITActivationState::NeedsDDI, JITActivationError::DDIMountFailure};
    assert(!coordinator.enableForProcess(42, kPairing));
    assert(coordinator.lastError() == JITActivationError::DDIMountFailure);
    assert(coordinator.state() == JITActivationState::NeedsDDI);

    backend.prepare = {JITActivationState::Ready, JITActivationError::None};
    assert(coordinator.prepareDevice(kPairing));
    backend.enable = {JITActivationState::Enabled, JITActivationError::None};
    assert(coordinator.enableForProcess(42, kPairing));
    assert(coordinator.state() == JITActivationState::Enabled);
    assert(coordinator.lastError() == JITActivationError::None);

    coordinator.reset();
    assert(coordinator.state() == JITActivationState::Unavailable);
    assert(coordinator.lastError() == JITActivationError::None);

    jit::NullJITBackend nullBackend;
    jit::JITCoordinator nullCoordinator(nullBackend);
    assert(!nullCoordinator.prepareDevice(kPairing));
    assert(nullCoordinator.state() == JITActivationState::Unavailable);
    assert(nullCoordinator.lastError() == JITActivationError::ProviderFailure);

    assert(!PairingStore::isPairingReadable("/nonexistent/pairingFile.plist"));
    assert(PairingStore::defaultPairingFilePath().find("pairingFile.plist") != std::string::npos);

    assert(jit::isOSVersionSupported(17));
    assert(jit::isOSVersionSupported(27));
    assert(!jit::isOSVersionSupported(16));

    std::cout << "mosaic jit test passed" << std::endl;
    return 0;
}
