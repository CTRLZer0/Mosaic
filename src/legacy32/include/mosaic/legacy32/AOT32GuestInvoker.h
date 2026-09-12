/*
 * Mosaic — legacy iOS ARM32 AOT runtime.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: host-to-guest invocation boundary for pretranslated ARMv7 blocks.
 *
 * Original Mosaic AOT32 work. This interface is not derived from LiveExec32,
 * unidbg, Dynarmic, or another third-party execution backend.
 */
#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include <mosaic/core/Status.h>

namespace mosaic::legacy32 {

struct AOT32GuestCallResult {
    uint32_t r0 = 0;
    uint32_t r1 = 0;
    std::vector<uint8_t> aggregate;
};

class AOT32GuestInvoker {
public:
    virtual ~AOT32GuestInvoker() = default;

    /// Enters an already-translated ARM64 block corresponding to guestPC.
    /// No instruction translation or code generation is permitted by this
    /// interface at runtime.
    virtual core::Status invoke(uint32_t guestPC,
                                std::span<const uint32_t> argumentWords,
                                AOT32GuestCallResult& result) = 0;
};

}  // namespace mosaic::legacy32
