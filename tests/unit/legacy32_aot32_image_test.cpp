/*
 * Mosaic — legacy iOS ARM32 AOT32 artifact contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/AOT32Image.h>

#include <cassert>
#include <cstdint>
#include <utility>

using namespace mosaic::legacy32;

namespace {

AOT32Artifact makeDualModeArtifact() {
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

    AOT32BlockRecord arm;
    arm.guestPC = 0x1000U;
    arm.guestSize = 4;
    arm.hostCodeOffset = 0;
    arm.hostCodeSize = 4;
    arm.mode = AOT32BlockMode::Arm;

    AOT32BlockRecord thumb;
    thumb.guestPC = 0x1000U;
    thumb.guestSize = 2;
    thumb.hostCodeOffset = 4;
    thumb.hostCodeSize = 4;
    thumb.mode = AOT32BlockMode::Thumb;

    artifact.blocks = {arm, thumb};
    artifact.code.resize(8, 0);
    return artifact;
}

}  // namespace

int main() {
    {
        auto artifact = makeDualModeArtifact();
        const auto status = AOT32Image::validate(artifact);
        assert(status);

        const auto* arm = AOT32Image::findBlock(artifact, 0x1000U, AOT32BlockMode::Arm);
        const auto* thumb = AOT32Image::findBlock(artifact, 0x1000U, AOT32BlockMode::Thumb);
        assert(arm != nullptr);
        assert(thumb != nullptr);
        assert(arm != thumb);
        assert(arm->hostCodeOffset == 0);
        assert(thumb->hostCodeOffset == 4);
        assert(AOT32Image::findBlock(artifact, 0x2000U, AOT32BlockMode::Arm) == nullptr);
    }

    {
        auto artifact = makeDualModeArtifact();
        std::swap(artifact.blocks[0], artifact.blocks[1]);
        assert(!AOT32Image::validate(artifact));
    }

    {
        auto artifact = makeDualModeArtifact();
        artifact.header.flags |= 1U << 31U;
        assert(!AOT32Image::validate(artifact));
    }

    {
        auto artifact = makeDualModeArtifact();
        artifact.blocks[1].guestPC = 0x1001U;
        assert(!AOT32Image::validate(artifact));
    }

    {
        auto artifact = makeDualModeArtifact();
        artifact.header.flags = 0;
        // The same PC has an ARM translation too, so changing the entry mode is
        // valid and resolves to the ARM block rather than the Thumb block.
        assert(AOT32Image::validate(artifact));
        assert(AOT32Image::findBlock(artifact, artifact.header.guestEntryPoint,
                                     AOT32BlockMode::Arm) != nullptr);
    }

    return 0;
}
