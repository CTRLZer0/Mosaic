/*
 * Mosaic — dynamic binary translation frontend
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: DBT frontend contracts and XIR handoff. Guest ISA decoders lower
 * machine-code bytes into the same XIR consumed by Mosaic XEC.
 * Changelog:
 * - 2026-09-01: propagate frontend-proven natural fallthrough into XIR cache metadata.
 * - 2026-08-31: add decoder-to-XIR generational translation path.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/exec/XECTranslationCache.h>

namespace mosaic::dbt {

struct TranslatedBlock {
    uint64_t guestPC = 0;
    uint32_t hostCodeSize = 0;
};

struct XIRTranslationRequest {
    uint64_t guestPC = 0;
    uint64_t generation = 0;
    std::span<const std::byte> guestCode;

    // Exact guest address reached when the decoded block naturally falls
    // through. Zero means the frontend cannot prove a fallthrough edge.
    uint64_t fallthroughGuestAddress = 0;
};

struct XIRTranslatedBlock {
    exec::XECBlockKey key;
    std::shared_ptr<const exec::XIRTranslation> translation;
};

class GuestBlockDecoder {
public:
    virtual ~GuestBlockDecoder() = default;

    [[nodiscard]] virtual core::Status decodeBlock(
        uint64_t guestPC,
        std::span<const std::byte> guestCode,
        std::vector<exec::XIRInstruction>& output) = 0;
};

class TranslationEngine {
public:
    // Legacy placeholder retained for existing callers while the x86_64
    // frontend is implemented against translateToXIR().
    [[nodiscard]] core::Status translateBlock(uint64_t guestPC, TranslatedBlock& out);

    [[nodiscard]] core::Status translateToXIR(
        const XIRTranslationRequest& request,
        GuestBlockDecoder& decoder,
        exec::XECTranslationCache& cache,
        XIRTranslatedBlock& out);
};

}  // namespace mosaic::dbt
