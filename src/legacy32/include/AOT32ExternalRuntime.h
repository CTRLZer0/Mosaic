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
#include <Arm32State.h>

namespace mosaic::legacy32 {

struct AOT32GuestTransfer {
    // Encoded ARM32 target. Thumb uses architectural bit 0.
    uint32_t targetAddress = 0;
};

struct AOT32ProcessExit {
    int32_t exitCode = 0;
};

class AOT32ExternalRuntime {
public:
    virtual ~AOT32ExternalRuntime() = default;

    virtual bool ownsTarget(uint32_t guestAddress) const = 0;

    // Invoke one registered external target using guest ARM32 state as the ABI
    // boundary. Implementations may update argument/result registers and guest
    // memory but do not directly mutate guest control flow.
    virtual core::Status invoke(uint32_t guestAddress, Arm32State& state) = 0;

    // Some runtime trampolines (notably objc_msgSend) resolve to an IMP that is
    // itself guest code. The service requests that transfer explicitly so each
    // execution backend can resume it according to its own immutable/DBT policy.
    virtual bool consumeGuestTransfer(AOT32GuestTransfer& transfer) {
        transfer = {};
        return false;
    }

    // Noreturn platform calls such as exit/_exit terminate the guest process at
    // the runtime boundary instead of fabricating a return into guest code.
    virtual bool consumeProcessExit(AOT32ProcessExit& processExit) {
        processExit = {};
        return false;
    }
};

}  // namespace mosaic::legacy32
