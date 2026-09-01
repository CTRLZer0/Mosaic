/*
 * Mosaic — XIR register usage analysis
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XIRRegisterUsage.h>

#include <mosaic/exec/XIRAnalysis.h>

namespace mosaic::exec {

XIRRegisterUsage analyzeXIRRegisterUsage(
    std::span<const XIRInstruction> program) noexcept {
    XIRRegisterUsage usage;
    uint32_t writtenMask = 0;
    bool predicateWritten = false;

    for (const auto& instruction : program) {
        const auto access = xirInstructionAccess(instruction);
        if (!access.validOpcode || !access.validRegisters) continue;

        usage.readMask |= access.readRegisterMask;
        usage.liveInMask |= access.readRegisterMask & ~writtenMask;
        usage.writeMask |= access.writeRegisterMask;
        writtenMask |= access.writeRegisterMask;

        if (access.readsPredicate) {
            usage.readsPredicate = true;
            if (!predicateWritten) usage.predicateLiveIn = true;
        }
        if (access.writesPredicate) {
            usage.writesPredicate = true;
            predicateWritten = true;
        }
    }

    return usage;
}

}  // namespace mosaic::exec
