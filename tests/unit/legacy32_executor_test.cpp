/*
 * Mosaic — AOT32 executor contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <AOT32Executor.h>
#include <mosaic/vfs/VirtualFileSystem.h>

#include <cassert>
#include <cstdint>

using namespace mosaic::legacy32;

namespace {

AOT32Artifact makeArtifact() {
    AOT32Artifact artifact;
    artifact.header.flags = kAOT32FlagEntryThumb | kAOT32FlagSharedEntryTrampoline;
    artifact.header.guestEntryPoint = 0x1000U;
    artifact.header.blockCount = 2;
    artifact.header.thunkCount = 0;
    artifact.header.blockTableOffset = sizeof(AOT32Header);
    artifact.header.thunkTableOffset =
        artifact.header.blockTableOffset + 2U * sizeof(AOT32BlockRecord);
    artifact.header.codeOffset = kAOT32CodeAlignment;
    artifact.header.codeSize = 80;

    AOT32BlockRecord first;
    first.guestPC = 0x1000U;
    first.guestSize = 2;
    first.hostCodeOffset = 72;
    first.hostCodeSize = 4;
    first.mode = AOT32BlockMode::Thumb;

    AOT32BlockRecord second;
    second.guestPC = 0x1002U;
    second.guestSize = 2;
    second.hostCodeOffset = 76;
    second.hostCodeSize = 4;
    second.mode = AOT32BlockMode::Thumb;

    artifact.blocks = {first, second};
    artifact.code.resize(80, 0);
    assert(AOT32Image::validate(artifact));
    return artifact;
}

class ScriptedInvoker final : public AOT32BlockInvoker {
public:
    mosaic::core::Status invoke(const AOT32Artifact&,
                        const AOT32BlockRecord& block,
                        Arm32State& state,
                        AOT32RuntimeExit& exit) override {
        ++calls;
        if (block.guestPC == 0x1000U) {
            state.r[12] = 20U; // getpid
            exit.reason = AOT32RuntimeExitReason::SupervisorCall;
            exit.boundaryPC = 0x1000U;
            exit.resumePC = 0x1002U;
            exit.immediate = 0x80U;
            exit.targetMode = AOT32TargetMode::Thumb;
            return mosaic::core::Status::ok();
        }
        if (block.guestPC == 0x1002U) {
            state.r[0] = 42U;
            state.r[12] = 1U; // exit
            exit.reason = AOT32RuntimeExitReason::SupervisorCall;
            exit.boundaryPC = 0x1002U;
            exit.resumePC = 0x1004U;
            exit.immediate = 0x80U;
            exit.targetMode = AOT32TargetMode::Thumb;
            return mosaic::core::Status::ok();
        }
        return mosaic::core::Status::error(mosaic::core::StatusCode::InternalError,
                                   "unexpected AOT32 test block");
    }

    size_t calls = 0;
};

}  // namespace

int main() {
    auto artifact = makeArtifact();
    GuestAddressSpace memory;
    mosaic::vfs::VirtualFileSystem vfs;
    Darwin32SyscallDispatcher syscalls(memory, vfs);

    {
        Arm32State state;
        ScriptedInvoker invoker;
        AOT32ExecuteResult result;
        assert(AOT32Executor::run(artifact, state, invoker, syscalls, {}, result));
        assert(result.exited);
        assert(result.exitCode == 42);
        assert(result.runtimeBoundaries == 2U);
        assert(invoker.calls == 2U);
        assert(state.thumb());
        assert(state.pc == 0x1002U);
    }

    {
        Arm32State state;
        state.pc = 0x1002U;
        state.setThumb(true);
        ScriptedInvoker invoker;
        AOT32ExecuteConfig config;
        config.startAtStatePC = true;
        AOT32ExecuteResult result;
        assert(AOT32Executor::run(artifact, state, invoker, syscalls, config, result));
        assert(result.exited && result.exitCode == 42);
        assert(result.runtimeBoundaries == 1U && invoker.calls == 1U);
    }

    {
        Arm32State state;
        ScriptedInvoker invoker;
        AOT32ExecuteConfig config;
        config.maximumRuntimeBoundaries = 1;
        AOT32ExecuteResult result;
        assert(!AOT32Executor::run(artifact, state, invoker, syscalls, config, result));
        assert(result.runtimeBoundaries == 1U);
        assert(invoker.calls == 1U);
        assert(result.finalPC == 0x1002U);
    }

    {
        auto invalidArtifact = artifact;
        invalidArtifact.header.flags &= ~kAOT32FlagSharedEntryTrampoline;
        Arm32State state;
        ScriptedInvoker invoker;
        AOT32ExecuteResult result;
        assert(!AOT32Executor::run(invalidArtifact, state, invoker, syscalls, {}, result));
        assert(invoker.calls == 0U);
    }

    return 0;
}
