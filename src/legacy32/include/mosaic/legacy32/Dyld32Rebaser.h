/*
 * Mosaic — classic dyld ARM32 rebasing.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: bounded application of classic dyld rebase opcodes to a materialized
 * ARM32 GuestAddressSpace before final segment protections are installed.
 */
#pragma once

#include <cstdint>
#include <string>

#include <mosaic/core/Status.h>
#include <mosaic/legacy32/GuestAddressSpace.h>
#include <mosaic/loader/MachOLoader.h>

namespace mosaic::legacy32 {

struct Dyld32RebaseReport {
    uint64_t opcodeBytes = 0;
    uint64_t rebaseOperations = 0;
};

class Dyld32Rebaser {
public:
    // image segment addresses are preferred VM addresses. `slide` is added both
    // to the location being rebased and to the 32-bit value stored there.
    // This must run while materialized segments are still writable.
    static core::Status apply(const std::string& path,
                              const loader::ImageInfo& image,
                              GuestAddressSpace& memory,
                              int64_t slide,
                              Dyld32RebaseReport* report = nullptr);
};

}  // namespace mosaic::legacy32
