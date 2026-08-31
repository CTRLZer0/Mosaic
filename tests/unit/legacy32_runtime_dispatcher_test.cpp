/*
 * Mosaic — AOT32 runtime dispatcher contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/AOT32RuntimeDispatcher.h>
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

    return 0;
}
