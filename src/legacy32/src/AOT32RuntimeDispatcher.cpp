/*
 * Mosaic — immutable AOT32 runtime dispatcher.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <AOT32RuntimeDispatcher.h>

#include <string>

namespace mosaic::legacy32 {
namespace {

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status unsupported(const char* message) {
    return core::Status::error(core::StatusCode::Unsupported, message);
}

core::Status resolveBlock(const AOT32Artifact& artifact,
                          Arm32State& state,
                          uint32_t guestPC,
                          AOT32BlockMode mode,
                          AOT32DispatchDecision& decision) {
    const uint32_t alignment = mode == AOT32BlockMode::Thumb ? 2U : 4U;
    if ((guestPC & (alignment - 1U)) != 0) {
        return invalid("AOT32 runtime target is misaligned for its instruction mode");
    }

    const auto* block = AOT32Image::findBlock(artifact, guestPC, mode);
    if (block == nullptr) {
        return unsupported("AOT32 runtime target was not pretranslated into the immutable artifact");
    }

    state.pc = guestPC;
    state.setThumb(mode == AOT32BlockMode::Thumb);
    decision.disposition = AOT32DispatchDisposition::Continue;
    decision.nextBlock = block;
    decision.exitCode = 0;
    return core::Status::ok();
}

core::Status resolveIndirect(const AOT32Artifact& artifact,
                             Arm32State& state,
                             uint32_t rawTarget,
                             AOT32DispatchDecision& decision) {
    if ((rawTarget & 1U) != 0) {
        return resolveBlock(artifact, state, rawTarget & ~1U,
                            AOT32BlockMode::Thumb, decision);
    }
    if ((rawTarget & 3U) != 0) {
        return invalid("AOT32 indirect ARM target is not word aligned");
    }
    return resolveBlock(artifact, state, rawTarget,
                        AOT32BlockMode::Arm, decision);
}

core::Status resumeMode(AOT32TargetMode mode, AOT32BlockMode& blockMode) {
    switch (mode) {
        case AOT32TargetMode::Arm:
            blockMode = AOT32BlockMode::Arm;
            return core::Status::ok();
        case AOT32TargetMode::Thumb:
            blockMode = AOT32BlockMode::Thumb;
            return core::Status::ok();
        case AOT32TargetMode::FromAddressBit0:
            return invalid("AOT32 fixed resume target cannot use address-bit mode selection");
    }
    return invalid("AOT32 runtime exit contains an invalid target mode");
}

core::Status contextualizeMissingTarget(
    core::Status status,
    const AOT32RuntimeExit& exit,
    std::span<const AOT32SeedProvenanceRecord> provenance) {
    if (status || status.code != core::StatusCode::Unsupported) return status;
    return core::Status::error(
        status.code,
        AOT32Diagnostics::unresolvedIndirectTarget(
            exit.boundaryPC, exit.targetAddress, provenance));
}

core::Status continueExternal(uint32_t target,
                              AOT32DispatchDecision& decision) {
    if (target == 0U) return invalid("AOT32 external continuation target is null");
    decision.disposition = AOT32DispatchDisposition::ContinueExternal;
    decision.nextBlock = nullptr;
    decision.externalTarget = target;
    decision.exitCode = 0;
    return core::Status::ok();
}

core::Status dispatchExternal(const AOT32Artifact& artifact,
                              Arm32State& state,
                              const AOT32RuntimeExit& exit,
                              bool tailCall,
                              AOT32ExternalRuntime& externalRuntime,
                              AOT32DispatchDecision& decision) {
    if (!externalRuntime.ownsTarget(exit.targetAddress)) {
        return unsupported("AOT32 external runtime does not own the requested target");
    }

    // The source T bit is authoritative for a normal call's fallthrough. The
    // external service may update arithmetic flags/results, but it cannot choose
    // a new arbitrary PC. Tail calls return through the already-materialized LR.
    const AOT32BlockMode sourceMode = state.thumb()
        ? AOT32BlockMode::Thumb
        : AOT32BlockMode::Arm;
    auto status = externalRuntime.invoke(exit.targetAddress, state);
    if (!status) return status;

    AOT32ProcessExit processExit;
    if (externalRuntime.consumeProcessExit(processExit)) {
        decision.disposition = AOT32DispatchDisposition::Stop;
        decision.nextBlock = nullptr;
        decision.exitCode = processExit.exitCode;
        return core::Status::ok();
    }

    AOT32GuestTransfer transfer;
    if (externalRuntime.consumeGuestTransfer(transfer)) {
        if (transfer.targetAddress == 0U) {
            return invalid("AOT32 external runtime requested a null guest transfer");
        }
        if (externalRuntime.ownsTarget(transfer.targetAddress)) {
            return continueExternal(transfer.targetAddress, decision);
        }
        return resolveIndirect(artifact, state, transfer.targetAddress, decision);
    }

    if (tailCall) {
        if (externalRuntime.ownsTarget(state.lr)) {
            return continueExternal(state.lr, decision);
        }
        return resolveIndirect(artifact, state, state.lr, decision);
    }
    if (exit.resumePC == 0U) {
        return invalid("AOT32 external call has no immutable guest resume PC");
    }
    return resolveBlock(artifact, state, exit.resumePC, sourceMode, decision);
}

}  // namespace

core::Status AOT32RuntimeDispatcher::dispatch(
    const AOT32Artifact& artifact,
    Arm32State& state,
    const AOT32RuntimeExit& exit,
    Darwin32SyscallDispatcher& syscalls,
    AOT32DispatchDecision& decision,
    std::span<const AOT32SeedProvenanceRecord> provenance,
    AOT32ExternalRuntime* externalRuntime) {
    decision = {};

    switch (exit.reason) {
        case AOT32RuntimeExitReason::IndirectBranch:
        case AOT32RuntimeExitReason::IndirectCall: {
            if (externalRuntime != nullptr &&
                externalRuntime->ownsTarget(exit.targetAddress)) {
                return dispatchExternal(
                    artifact, state, exit,
                    exit.reason == AOT32RuntimeExitReason::IndirectBranch,
                    *externalRuntime, decision);
            }
            auto status = resolveIndirect(artifact, state, exit.targetAddress, decision);
            return contextualizeMissingTarget(status, exit, provenance);
        }

        case AOT32RuntimeExitReason::SupervisorCall: {
            SyscallOutcome outcome;
            auto status = syscalls.dispatch(state, exit.immediate, outcome);
            if (!status) return status;
            if (outcome.stopRequested) {
                decision.disposition = AOT32DispatchDisposition::Stop;
                decision.nextBlock = nullptr;
                decision.exitCode = outcome.exitCode;
                return core::Status::ok();
            }

            AOT32BlockMode mode = AOT32BlockMode::Arm;
            if (!(status = resumeMode(exit.targetMode, mode))) return status;
            return resolveBlock(artifact, state, exit.resumePC, mode, decision);
        }

        case AOT32RuntimeExitReason::ObjectiveC:
        case AOT32RuntimeExitReason::Framework:
            if (externalRuntime == nullptr) {
                return unsupported("AOT32 Objective-C/framework runtime exit has no registered service");
            }
            return dispatchExternal(artifact, state, exit, false,
                                    *externalRuntime, decision);

        case AOT32RuntimeExitReason::Fault:
            return core::Status::error(core::StatusCode::InternalError,
                                       "AOT32 translated code reported a guest fault");

        case AOT32RuntimeExitReason::None:
            return invalid("AOT32 runtime returned without an exit reason");
    }

    return invalid("AOT32 runtime returned an unknown exit reason");
}

}  // namespace mosaic::legacy32
