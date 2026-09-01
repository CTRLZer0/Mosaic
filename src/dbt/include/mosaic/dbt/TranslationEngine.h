/*
 * Mosaic — generic guest-to-host block translation engine.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: translates object-format-independent guest blocks into immutable
 * AArch64 fragments. Binary loading, ABI policy and runtime dispatch remain
 * separate layers.
 */
#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/dbt/TranslationProfile.h>
#include <mosaic/dbt/X86_64Decoder.h>

namespace mosaic::dbt {

constexpr uint8_t kDispatcherTargetRegister = 16;

struct TranslatedBlock {
    uint64_t guestPC = 0;
    uint32_t guestSize = 0;
    std::vector<uint32_t> hostWords;
    BlockExitKind exitKind = BlockExitKind::Fallthrough;
    uint64_t exitTarget = 0;
    uint8_t dynamicTargetHostRegister = 0xff;
};

class TranslationEngine {
public:
    explicit TranslationEngine(
        TranslationProfile profile = TranslationProfile::darwinX86_64ToAArch64())
        : profile_(profile) {}

    const TranslationProfile& profile() const { return profile_; }

    core::Status translateBlock(std::span<const uint8_t> guestBytes,
                                uint64_t guestPC, TranslatedBlock& out) const;

private:
    TranslationProfile profile_;
};

}  // namespace mosaic::dbt
