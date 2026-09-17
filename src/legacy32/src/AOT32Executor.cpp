/*
 * Mosaic — AOT32 execution loop.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <AOT32Executor.h>

#include <iomanip>
#include <sstream>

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

    AOT32BlockMode entryMode =
        (artifact.header.flags & kAOT32FlagEntryThumb) != 0
            ? AOT32BlockMode::Thumb
            : AOT32BlockMode::Arm;
    uint32_t entryPC = artifact.header.guestEntryPoint;
    if (config.startAtStatePC) {
        if (state.pc == 0U) {
            return invalid("AOT32 initial guest state has a null PC");
        }
        entryPC = state.pc & ~uint32_t{1U};
        entryMode = state.thumb() ? AOT32BlockMode::Thumb : AOT32BlockMode::Arm;
    }
    const AOT32BlockRecord* current = AOT32Image::findBlock(
        artifact, entryPC, entryMode);
    if (current == nullptr) {
        return core::Status::error(
            config.startAtStatePC ? core::StatusCode::Unsupported
                                  : core::StatusCode::IntegrityFailure,
            config.startAtStatePC
                ? "AOT32 artifact does not contain the prepared initial guest block"
                : "AOT32 validated artifact lost its entry block");
    }

    state.pc = current->guestPC;
    state.setThumb(current->mode == AOT32BlockMode::Thumb);
    uint32_t pendingExternalTarget = 0U;

    for (;;) {
        if (result.runtimeBoundaries >= config.maximumRuntimeBoundaries) {
            result.finalPC = state.pc;
            return unsupported("AOT32 execution exceeded the configured runtime-boundary budget");
        }

        AOT32RuntimeExit exit{};
        if (pendingExternalTarget != 0U) {
            exit.reason = AOT32RuntimeExitReason::IndirectBranch;
            exit.boundaryPC = state.pc;
            exit.targetAddress = pendingExternalTarget;
            pendingExternalTarget = 0U;
        } else {
            if (current == nullptr) {
                result.finalPC = state.pc;
                return core::Status::error(core::StatusCode::IntegrityFailure,
                                           "AOT32 executor has neither a guest block nor an external continuation");
            }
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
        }
        ++result.runtimeBoundaries;

        AOT32DispatchDecision decision;
        status = AOT32RuntimeDispatcher::dispatch(
            artifact, state, exit, syscalls, decision, {}, config.externalRuntime);
        if (!status) {
            result.finalPC = state.pc;
            if (status.code == core::StatusCode::Unsupported) {
                std::ostringstream diagnostic;
                diagnostic << status.message
                           << " [reason=" << static_cast<unsigned>(exit.reason)
                           << " boundary=0x" << std::hex << std::setw(8) << std::setfill('0')
                           << exit.boundaryPC
                           << " target=0x" << std::setw(8) << exit.targetAddress
                           << " resume=0x" << std::setw(8) << exit.resumePC
                           << " state_pc=0x" << std::setw(8) << state.pc
                           << " lr=0x" << std::setw(8) << state.lr
                           << " mode=" << (state.thumb() ? "thumb" : "arm") << ']';
                return core::Status::error(status.code, diagnostic.str());
            }
            return status;
        }

        if (decision.disposition == AOT32DispatchDisposition::Stop) {
            result.exited = true;
            result.exitCode = decision.exitCode;
            result.finalPC = state.pc;
            return core::Status::ok();
        }
        if (decision.disposition == AOT32DispatchDisposition::ContinueExternal) {
            if (decision.externalTarget == 0U || decision.nextBlock != nullptr) {
                result.finalPC = state.pc;
                return core::Status::error(core::StatusCode::IntegrityFailure,
                                           "AOT32 dispatcher returned an invalid external continuation");
            }
            pendingExternalTarget = decision.externalTarget;
            current = nullptr;
            continue;
        }
        if (decision.nextBlock == nullptr || decision.externalTarget != 0U) {
            result.finalPC = state.pc;
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "AOT32 dispatcher requested guest continuation without a valid block");
        }
        current = decision.nextBlock;
    }
}

}  // namespace mosaic::legacy32
