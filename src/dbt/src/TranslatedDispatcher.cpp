/*
 * Mosaic — architecture-neutral translated block dispatcher contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/dbt/TranslatedDispatcher.h>

#include <algorithm>

namespace mosaic::dbt {

DispatchDecision TranslatedDispatcher::entry(const TranslatedAOTDescription& artifact) {
    return {DispatchAction::ExecuteTranslatedBlock, artifact.header.guestEntryPC};
}

const TranslatedAOTBlockDescriptor* TranslatedDispatcher::findBlock(
    const TranslatedAOTDescription& artifact, uint64_t guestPC) {
    const auto& blocks = artifact.blocks;
    const auto position = std::lower_bound(
        blocks.begin(), blocks.end(), guestPC,
        [](const TranslatedAOTBlockDescriptor& block, uint64_t pc) {
            return block.guestPC < pc;
        });
    return position != blocks.end() && position->guestPC == guestPC ? &*position : nullptr;
}

core::Status TranslatedDispatcher::complete(
    const TranslatedAOTBlockDescriptor& block,
    uint64_t dynamicTarget,
    DispatchDecision& decision) {
    const auto exitKind = static_cast<BlockExitKind>(block.exitKind);
    switch (exitKind) {
        case BlockExitKind::Fallthrough:
        case BlockExitKind::DirectJump:
        case BlockExitKind::DirectCall:
            decision = {DispatchAction::ExecuteTranslatedBlock, block.exitTarget};
            return core::Status::ok();

        case BlockExitKind::Return:
        case BlockExitKind::IndirectJump:
        case BlockExitKind::IndirectCall:
        case BlockExitKind::ConditionalJump:
            if (block.dynamicTargetHostRegister == 0xffU) {
                decision = {DispatchAction::AOTCoverageFailure, dynamicTarget};
                return core::Status::error(
                    core::StatusCode::InvalidFormat,
                    "translated dynamic exit does not expose a target register");
            }
            // The runtime still performs the sorted AOT PC-map lookup on the
            // next step. A dynamic target outside the precompiled map therefore
            // becomes AOTCoverageFailure rather than a translation request.
            decision = {DispatchAction::ExecuteTranslatedBlock, dynamicTarget};
            return core::Status::ok();

        case BlockExitKind::Syscall:
            decision = {DispatchAction::RuntimeExit, block.exitTarget,
                        RuntimeExitKind::Syscall};
            return core::Status::ok();
    }

    decision = {};
    return core::Status::error(core::StatusCode::InvalidFormat,
                               "translated block has an unknown exit kind");
}

}  // namespace mosaic::dbt
