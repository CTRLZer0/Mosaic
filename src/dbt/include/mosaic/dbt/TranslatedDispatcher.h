/*
 * Mosaic — architecture-neutral translated block dispatcher contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: derives the next guest action from translated block metadata. It is
 * independent of x86 decoding, Mach-O, ELF and executable-memory policy.
 */
#pragma once

#include <cstdint>

#include <mosaic/core/Status.h>
#include <mosaic/dbt/TranslatedAOT.h>

namespace mosaic::dbt {

enum class DispatchAction : uint8_t {
    ExecuteTranslatedBlock,
    RuntimeExit,
    AOTCoverageFailure,
};

enum class RuntimeExitKind : uint8_t {
    None,
    Syscall,
    ExternalTarget,
};

struct DispatchDecision {
    DispatchAction action = DispatchAction::AOTCoverageFailure;
    uint64_t guestPC = 0;
    RuntimeExitKind runtimeExitKind = RuntimeExitKind::None;
};

class TranslatedDispatcher {
public:
    static DispatchDecision entry(const TranslatedAOTDescription& artifact);

    static const TranslatedAOTBlockDescriptor* findBlock(
        const TranslatedAOTDescription& artifact, uint64_t guestPC);

    static core::Status complete(
        const TranslatedAOTBlockDescriptor& block,
        uint64_t dynamicTarget,
        DispatchDecision& decision);
};

}  // namespace mosaic::dbt
