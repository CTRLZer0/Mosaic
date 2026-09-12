/*
 * Mosaic — explicit external-call boundary for immutable AOT32 execution.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * External runtime services never translate guest instructions and never own
 * executable guest memory. They may service only predetermined virtual targets
 * emitted by preparation-time binding (for example historical iOS platform
 * imports), then return control to an already-translated AOT32 block.
 */
#pragma once

#include <cstdint>

#include <mosaic/core/Status.h>
#include <mosaic/legacy32/Arm32State.h>

namespace mosaic::legacy32 {

class AOT32ExternalRuntime {
public:
    virtual ~AOT32ExternalRuntime() = default;

    virtual bool ownsTarget(uint32_t guestAddress) const = 0;

    // Invoke one registered external target using guest ARM32 state as the ABI
    // boundary. Implementations may update argument/result registers and guest
    // memory but must not alter guest PC to arbitrary code or generate host code.
    virtual core::Status invoke(uint32_t guestAddress, Arm32State& state) = 0;
};

}  // namespace mosaic::legacy32
