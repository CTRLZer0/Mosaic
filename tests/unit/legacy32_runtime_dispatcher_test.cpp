/*
 * Mosaic — AOT32 runtime dispatcher contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <AOT32RuntimeDispatcher.h>
#include <mosaic/vfs/VirtualFileSystem.h>

#include <cassert>
#include <cstdint>

using namespace mosaic::legacy32;

namespace {

AOT32Artifact makeArtifact() {
    AOT32Artifact artifact;
    artifact.header.flags = kAOT32FlagEntryThumb;
    artifact.header.guestEntryPoint = 0x1000U;
    artifact.header.blockCount = 2;
    artifact.header.thunkCount = 0;
    artifact.header.blockTableOffset = sizeof(AOT32Header);
    artifact.header.thunkTableOffset =
        artifact.header.blockTableOffset + 2U * sizeof(AOT32BlockRecord);
    artifact.header.codeOffset = kAOT32CodeAlignment;
    artifact.header.codeSize = 8;

    AOT32BlockRecord thumb;
    thumb.guestPC = 0x1000U;
    thumb.guestSize = 2;
    thumb.hostCodeOffset = 0;
    thumb.hostCodeSize = 4;
    thumb.mode = AOT32BlockMode::Thumb;

    AOT32BlockRecord arm;
    arm.guestPC = 0x2000U;
    arm.guestSize = 4;
    arm.hostCodeOffset = 4;
    arm.hostCodeSize = 4;
    arm.mode = AOT32BlockMode::Arm;

    artifact.blocks = {thumb, arm};
    artifact.code.resize(8, 0);
    assert(AOT32Image::validate(artifact));
    return artifact;
}


class ChainedExternalRuntime final : public AOT32ExternalRuntime {
public:
    bool ownsTarget(uint32_t target) const override {
        return target == 0xf0fff000U || target == 0xf0fff030U;
    }

    mosaic::core::Status invoke(uint32_t target, Arm32State& state) override {
        ++calls;
        if (target == 0xf0fff000U) {
            state.lr = 0xf0fff030U;
            return mosaic::core::Status::ok();
        }
        if (target == 0xf0fff030U) {
            transfer_ = 0x1001U;
            return mosaic::core::Status::ok();
        }
        return mosaic::core::Status::error(mosaic::core::StatusCode::InvalidArgument,
                                            "unexpected external target");
    }

    bool consumeGuestTransfer(AOT32GuestTransfer& transfer) override {
        transfer = {};
        if (transfer_ == 0U) return false;
        transfer.targetAddress = transfer_;
        transfer_ = 0U;
        return true;
    }

    size_t calls = 0;
private:
    uint32_t transfer_ = 0U;
};
}  // namespace

int main() {
    auto artifact = makeArtifact();
    GuestAddressSpace memory;
    mosaic::vfs::VirtualFileSystem vfs;
    Darwin32SyscallDispatcher syscalls(memory, vfs);
    Arm32State state;
    AOT32DispatchDecision decision;

    {
        AOT32RuntimeExit exit;
        exit.reason = AOT32RuntimeExitReason::IndirectBranch;
        exit.targetAddress = 0x1001U;
        assert(AOT32RuntimeDispatcher::dispatch(artifact, state, exit,
                                                 syscalls, decision));
        assert(decision.disposition == AOT32DispatchDisposition::Continue);
        assert(decision.nextBlock != nullptr);
        assert(decision.nextBlock->guestPC == 0x1000U);
        assert(decision.nextBlock->mode == AOT32BlockMode::Thumb);
        assert(state.pc == 0x1000U);
        assert(state.thumb());
    }

    {
        AOT32RuntimeExit exit;
        exit.reason = AOT32RuntimeExitReason::IndirectCall;
        exit.targetAddress = 0x2000U;
        assert(AOT32RuntimeDispatcher::dispatch(artifact, state, exit,
                                                 syscalls, decision));
        assert(decision.nextBlock != nullptr);
        assert(decision.nextBlock->guestPC == 0x2000U);
        assert(decision.nextBlock->mode == AOT32BlockMode::Arm);
        assert(!state.thumb());
    }

    {
        AOT32RuntimeExit exit;
        exit.reason = AOT32RuntimeExitReason::IndirectBranch;
        exit.targetAddress = 0x2002U;
        assert(!AOT32RuntimeDispatcher::dispatch(artifact, state, exit,
                                                  syscalls, decision));
    }

    {
        AOT32RuntimeExit exit;
        exit.reason = AOT32RuntimeExitReason::IndirectBranch;
        exit.targetAddress = 0x3001U;
        assert(!AOT32RuntimeDispatcher::dispatch(artifact, state, exit,
                                                  syscalls, decision));
    }

    {
        state = {};
        state.r[12] = 20U; // getpid
        AOT32RuntimeExit exit;
        exit.reason = AOT32RuntimeExitReason::SupervisorCall;
        exit.immediate = 0x80U;
        exit.resumePC = 0x1000U;
        exit.targetMode = AOT32TargetMode::Thumb;
        assert(AOT32RuntimeDispatcher::dispatch(artifact, state, exit,
                                                 syscalls, decision));
        assert(decision.disposition == AOT32DispatchDisposition::Continue);
        assert(decision.nextBlock != nullptr);
        assert(decision.nextBlock->guestPC == 0x1000U);
        assert(state.r[0] != 0U);
        assert(state.thumb());
    }

    {
        state = {};
        state.r[0] = 7U;
        state.r[12] = 1U; // exit
        AOT32RuntimeExit exit;
        exit.reason = AOT32RuntimeExitReason::SupervisorCall;
        exit.immediate = 0x80U;
        exit.resumePC = 0x1000U;
        exit.targetMode = AOT32TargetMode::Thumb;
        assert(AOT32RuntimeDispatcher::dispatch(artifact, state, exit,
                                                 syscalls, decision));
        assert(decision.disposition == AOT32DispatchDisposition::Stop);
        assert(decision.nextBlock == nullptr);
        assert(decision.exitCode == 7);
    }

    {
        state = {};
        state.lr = 0xf0fff030U;
        ChainedExternalRuntime runtime;
        AOT32RuntimeExit exit;
        exit.reason = AOT32RuntimeExitReason::IndirectBranch;
        exit.boundaryPC = 0x3000U;
        exit.targetAddress = 0xf0fff000U;
        assert(AOT32RuntimeDispatcher::dispatch(artifact, state, exit,
                                                 syscalls, decision, {}, &runtime));
        assert(runtime.calls == 1U);
        assert(decision.disposition == AOT32DispatchDisposition::ContinueExternal);
        assert(decision.nextBlock == nullptr);
        assert(decision.externalTarget == 0xf0fff030U);

        AOT32RuntimeExit chained;
        chained.reason = AOT32RuntimeExitReason::IndirectBranch;
        chained.boundaryPC = 0x3000U;
        chained.targetAddress = decision.externalTarget;
        assert(AOT32RuntimeDispatcher::dispatch(artifact, state, chained,
                                                 syscalls, decision, {}, &runtime));
        assert(runtime.calls == 2U);
        assert(decision.disposition == AOT32DispatchDisposition::Continue);
        assert(decision.externalTarget == 0U);
        assert(decision.nextBlock != nullptr);
        assert(decision.nextBlock->guestPC == 0x1000U);
        assert(decision.nextBlock->mode == AOT32BlockMode::Thumb);
    }

    return 0;
}
