/*
 * Mosaic — AArch64 translated-block invocation primitive.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: enters immutable AArch64 fragments with an explicit register state.
 * It does not allocate executable memory, decode guest instructions, or own
 * guest ABI policy, so the primitive can be reused by any Mosaic translator.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include <mosaic/core/Status.h>
#include <mosaic/exec/AArch64ExecutionABI.h>

namespace mosaic::exec {

struct AArch64ExecutionState {
    std::array<uint64_t, kAArch64GuestGPRCount> gpr{};
    uint64_t guestAddressBias = 0;
    uint64_t dynamicTarget = 0;
};

class AArch64BlockInvoker {
public:
    core::Status invoke(const void* executableCode, size_t codeSize,
                        AArch64ExecutionState& state) const;
};

}  // namespace mosaic::exec
