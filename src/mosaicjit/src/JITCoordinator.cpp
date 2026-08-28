/*
 * Mosaic — JIT activation coordinator.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: device preparation and per-process JIT activation state machine.
 * Changelog:
 * - 2026-08-28: preserve actionable backend failure states instead of collapsing them to pairing/ready.
 */
#include <mosaic/jit/JITCoordinator.h>

namespace mosaic::jit {

namespace {

exec::JITActivationState stableFailureState(exec::JITActivationState reported,
                                            exec::JITActivationState fallback) {
    switch (reported) {
        case exec::JITActivationState::Unavailable:
        case exec::JITActivationState::NeedsPairing:
        case exec::JITActivationState::NeedsDDI:
        case exec::JITActivationState::Ready:
            return reported;
        case exec::JITActivationState::Attaching:
        case exec::JITActivationState::Enabled:
            return fallback;
    }
    return fallback;
}

exec::JITActivationError normalizedError(exec::JITActivationError error) {
    return error == exec::JITActivationError::None
        ? exec::JITActivationError::ProviderFailure
        : error;
}

}  // namespace

JITCoordinator::JITCoordinator(JITBackend& backend) : backend_(backend) {}

void JITCoordinator::reset() {
    state_ = exec::JITActivationState::Unavailable;
    error_ = exec::JITActivationError::None;
}

bool JITCoordinator::prepareDevice(const std::string& pairingFilePath) {
    state_ = exec::JITActivationState::NeedsDDI;
    error_ = exec::JITActivationError::None;

    const BackendOutcome outcome = backend_.prepareDevice(pairingFilePath);
    if (outcome.error != exec::JITActivationError::None ||
        outcome.state != exec::JITActivationState::Ready) {
        error_ = normalizedError(outcome.error);
        state_ = stableFailureState(outcome.state, exec::JITActivationState::Unavailable);
        return false;
    }

    state_ = exec::JITActivationState::Ready;
    error_ = exec::JITActivationError::None;
    return true;
}

bool JITCoordinator::enableForProcess(pid_t targetPID, const std::string& pairingFilePath) {
    if (state_ != exec::JITActivationState::Ready &&
        state_ != exec::JITActivationState::Enabled) {
        error_ = exec::JITActivationError::ProviderFailure;
        return false;
    }

    state_ = exec::JITActivationState::Attaching;
    error_ = exec::JITActivationError::None;
    const BackendOutcome outcome = backend_.enableForProcess(targetPID, pairingFilePath);
    if (outcome.error != exec::JITActivationError::None ||
        outcome.state != exec::JITActivationState::Enabled) {
        error_ = outcome.error == exec::JITActivationError::None
                     ? exec::JITActivationError::AttachFailure
                     : outcome.error;
        state_ = stableFailureState(outcome.state, exec::JITActivationState::Ready);
        return false;
    }

    state_ = exec::JITActivationState::Enabled;
    error_ = exec::JITActivationError::None;
    return true;
}

}  // namespace mosaic::jit
