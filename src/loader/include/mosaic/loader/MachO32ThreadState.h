/*
 * Mosaic — ARM32 Mach-O initial thread state.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic implementation of the public LC_UNIXTHREAD ARM state layout.
 * The complete state is preserved so AOT32 starts with the guest's real CPSR
 * (including Thumb state) instead of guessing instruction mode from an offset.
 */
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>

#include <mosaic/core/Status.h>
#include <mosaic/loader/MachOLoader.h>

namespace mosaic::loader {

struct Arm32InitialThreadState {
    std::array<uint32_t, 13> registers{};
    uint32_t sp = 0;
    uint32_t lr = 0;
    uint32_t pc = 0;   // canonical address; Thumb marker is carried by CPSR.T
    uint32_t cpsr = 0;

    bool thumb() const { return (cpsr & (1U << 5U)) != 0; }
};

class MachO32ThreadState {
public:
    // A missing LC_UNIXTHREAD is not itself an error (LC_MAIN images can exist);
    // in that case out is reset. Malformed or contradictory state fails closed.
    static core::Status decode(const std::string& imagePath,
                               const ImageInfo& image,
                               std::optional<Arm32InitialThreadState>& out);
};

}  // namespace mosaic::loader
