/*
 * Mosaic — AOT32 execution loop.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/AOT32Executor.h>

namespace mosaic::legacy32 {
namespace {

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status unsupported(const char* message) {
    return core::Status::error(core::StatusCode::Unsupported, message);
}

}  // namespace

core::Status AOT32Executor::run(const AOT32Artifact& artifact,
                                Arm32State& state,
                                AOT32BlockInvoker& invoker,
                                Darwin32SyscallDispatcher& syscalls,
                                const AOT32ExecuteConfig& config,
                                AOT32ExecuteResult& result) {
    result = {};

    auto status = AOT32Image::validate(artifact);
    if (!status) return status;
    if ((artifact.header.flags & kAOT32FlagSharedEntryTrampoline) == 0) {
        return invalid("AOT32 executor requires the shared entry-trampoline ABI");
    }
    if (config.maximumRuntimeBoundaries == 0) {
        return invalid("AOT32 runtime-boundary budget is zero");
    }

    const AOT32BlockMode entryMode =
        (artifact.header.flags & kAOT32FlagEntryThumb) != 0
            ? AOT32BlockMode::Thumb
            : AOT32BlockMode::Arm;
    const AOT32BlockRecord* current = AOT32Image::findBlock(
        artifact, artifact.header.guestEntryPoint, entryMode);
    if (current == nullptr) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "AOT32 validated artifact lost its entry block");
    }

    state.pc = current->guestPC;
    state.setThumb(current->mode == AOT32BlockMode::Thumb);

    for (;;) {
        if (result.runtimeBoundaries >= config.maximumRuntimeBoundaries) {
            result.finalPC = state.pc;
            return unsupported("AOT32 execution exceeded the configured runtime-boundary budget");
        }

        AOT32RuntimeExit exit{};
        status = invoker.invoke(artifact, *current, state, exit);
        if (!status) {
            result.finalPC = state.pc;
            return status;
        }
        if (exit.reason == AOT32RuntimeExitReason::None) {
            result.finalPC = state.pc;
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "AOT32 translated code returned without a runtime-exit reason");
        }
        ++result.runtimeBoundaries;

        AOT32DispatchDecision decision;
        status = AOT32RuntimeDispatcher::dispatch(artifact, state, exit,
                                                   syscalls, decision);
        if (!status) {
            result.finalPC = state.pc;
            return status;
        }

        if (decision.disposition == AOT32DispatchDisposition::Stop) {
            result.exited = true;
            result.exitCode = decision.exitCode;
            result.finalPC = state.pc;
            return core::Status::ok();
        }
        if (decision.nextBlock == nullptr) {
            result.finalPC = state.pc;
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "AOT32 dispatcher requested continuation without a block");
        }
        current = decision.nextBlock;
    }
}

}  // namespace mosaic::legacy32
