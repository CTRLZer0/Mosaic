/*
 * Mosaic — reusable translated-execution session.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/dbt/TranslatedExecutionSession.h>

#include <algorithm>
#include <cstring>
#include <limits>
#include <utility>

#include <mosaic/exec/AArch64ExecutionABI.h>

namespace mosaic::dbt {
namespace {

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

}  // namespace

core::Status TranslatedExecutionSession::initialize(
    std::span<const uint8_t> metadata,
    std::span<const uint8_t> executableCode,
    std::span<uint8_t> guestPayload) {
    initialized_ = false;
    description_ = {};
    executableCode_ = {};
    guestPayload_ = {};
    externalTargets_.clear();

    if (metadata.size() < sizeof(TranslatedAOTHeader)) {
        return invalid("translated runtime metadata is truncated");
    }

    TranslatedAOTDescription description;
    std::memcpy(&description.header, metadata.data(), sizeof(description.header));
    if (description.header.blockCount >
        std::numeric_limits<size_t>::max() / sizeof(TranslatedAOTBlockDescriptor)) {
        return invalid("translated runtime block table is too large");
    }
    const size_t tableBytes = static_cast<size_t>(description.header.blockCount) *
                              sizeof(TranslatedAOTBlockDescriptor);
    if (tableBytes > metadata.size() - sizeof(TranslatedAOTHeader) ||
        metadata.size() != sizeof(TranslatedAOTHeader) + tableBytes) {
        return invalid("translated runtime metadata size is inconsistent");
    }

    description.blocks.resize(static_cast<size_t>(description.header.blockCount));
    if (tableBytes != 0) {
        std::memcpy(description.blocks.data(),
                    metadata.data() + sizeof(TranslatedAOTHeader), tableBytes);
    }

    auto status = validateTranslatedAOTModel(description);
    if (!status) return status;
    if (description.header.hostISA != static_cast<uint8_t>(HostISA::AArch64)) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "translated execution session requires AArch64 host code");
    }
    if (executableCode.size() != description.header.codeSize ||
        guestPayload.size() != description.header.guestPayloadSize) {
        return invalid("translated runtime carrier regions do not match metadata");
    }

    exec::GuestAddressBias addressBias;
    status = exec::GuestAddressBias::create(description.header.guestBase,
                                            guestPayload.data(), addressBias);
    if (!status) return status;

    description_ = std::move(description);
    executableCode_ = executableCode;
    guestPayload_ = guestPayload;
    addressBias_ = addressBias;
    initialized_ = true;
    return core::Status::ok();
}

core::Status TranslatedExecutionSession::setExternalTargets(
    std::span<const uint64_t> guestPCs) {
    if (!initialized_) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "translated execution session is not initialized");
    }
    std::vector<uint64_t> targets(guestPCs.begin(), guestPCs.end());
    std::sort(targets.begin(), targets.end());
    if (std::adjacent_find(targets.begin(), targets.end()) != targets.end()) {
        return invalid("translated external target table contains duplicates");
    }
    for (const uint64_t target : targets) {
        if (TranslatedDispatcher::findBlock(description_, target) != nullptr) {
            return invalid("translated external target overlaps an AOT block");
        }
    }
    externalTargets_ = std::move(targets);
    return core::Status::ok();
}

bool TranslatedExecutionSession::isExternalTarget(uint64_t guestPC) const noexcept {
    return std::binary_search(externalTargets_.begin(), externalTargets_.end(), guestPC);
}

core::Status TranslatedExecutionSession::reset(TranslatedExecutionState& state) const {
    if (!initialized_) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "translated execution session is not initialized");
    }
    state = {};
    state.guestPC = description_.header.guestEntryPC;
    state.host.guestAddressBias = addressBias_.additiveBias();
    return core::Status::ok();
}

core::Status TranslatedExecutionSession::dynamicTargetFor(
    const TranslatedAOTBlockDescriptor& block,
    const exec::AArch64ExecutionState& state,
    uint64_t& target) const {
    const uint8_t hostRegister = block.dynamicTargetHostRegister;
    if (hostRegister == 0xffU) {
        target = 0;
        return core::Status::ok();
    }
    if (hostRegister < state.gpr.size()) {
        target = state.gpr[hostRegister];
        return core::Status::ok();
    }
    if (hostRegister == exec::kAArch64DynamicTargetRegister) {
        target = state.dynamicTarget;
        return core::Status::ok();
    }
    return core::Status::error(core::StatusCode::Unsupported,
                               "translated dynamic target register is not captured by the invoker ABI");
}

core::Status TranslatedExecutionSession::executeOne(
    TranslatedExecutionState& state,
    DispatchDecision& decision) const {
    if (!initialized_) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "translated execution session is not initialized");
    }

    const auto* block = TranslatedDispatcher::findBlock(description_, state.guestPC);
    if (block == nullptr) {
        if (isExternalTarget(state.guestPC)) {
            decision = {DispatchAction::RuntimeExit, state.guestPC,
                        RuntimeExitKind::ExternalTarget};
            return core::Status::ok();
        }
        // Strict AOT-only invariant: the runtime never translates or allocates
        // executable code to recover an uncovered PC. Coverage must be fixed by
        // the pre-launch compiler/discovery phase and the guest fails closed.
        decision = {DispatchAction::AOTCoverageFailure, state.guestPC};
        return core::Status::ok();
    }
    if (block->hostCodeOffset > executableCode_.size() ||
        block->hostCodeSize > executableCode_.size() - block->hostCodeOffset) {
        return invalid("translated block lies outside executable carrier code");
    }

    const auto code = executableCode_.subspan(
        static_cast<size_t>(block->hostCodeOffset),
        static_cast<size_t>(block->hostCodeSize));
    state.host.guestAddressBias = addressBias_.additiveBias();
    auto status = invoker_.invoke(code.data(), code.size(), state.host);
    if (!status) return status;

    uint64_t dynamicTarget = 0;
    status = dynamicTargetFor(*block, state.host, dynamicTarget);
    if (!status) return status;
    status = TranslatedDispatcher::complete(*block, dynamicTarget, decision);
    if (!status) return status;

    if (decision.action == DispatchAction::ExecuteTranslatedBlock ||
        decision.action == DispatchAction::RuntimeExit) {
        state.guestPC = decision.guestPC;
    }
    return core::Status::ok();
}

}  // namespace mosaic::dbt
