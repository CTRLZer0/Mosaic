/*
 * Mosaic — architecture-neutral translated block dispatcher contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/dbt/TranslatedDispatcher.h>

namespace mosaic::dbt {

DispatchDecision TranslatedDispatcher::entry(const TranslatedAOTDescription& artifact) {
    return {DispatchAction::ExecuteTranslatedBlock, artifact.header.guestEntryPC};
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
            if (block.dynamicTargetHostRegister == 0xffU) {
                decision = {DispatchAction::MissingTarget, dynamicTarget};
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "translated return does not expose a dynamic target register");
            }
            decision = {DispatchAction::ExecuteTranslatedBlock, dynamicTarget};
            return core::Status::ok();

        case BlockExitKind::Syscall:
            decision = {DispatchAction::RuntimeExit, block.exitTarget};
            return core::Status::ok();
    }

    decision = {};
    return core::Status::error(core::StatusCode::InvalidFormat,
                               "translated block has an unknown exit kind");
}

}  // namespace mosaic::dbt
