/*
 * Mosaic — translated artifact Mach-O carrier.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: packages an already-validated translated artifact into a minimal
 * native Mach-O dylib carrier. Code signing and dyld loading remain external.
 */
#pragma once

#include <cstdint>
#include <span>
#include <string>

#include <mosaic/core/Status.h>
#include <mosaic/dbt/TranslatedAOT.h>
#include <mosaic/loader/MachODylibBuilder.h>

namespace mosaic::dbt {

struct TranslatedMachOCarrierOptions {
    std::string installName = "@rpath/MosaicTranslated.dylib";
    uint32_t platform = loader::kMachOPlatformIOS;
    uint32_t minimumOS = 0x00110400U;  // iOS 17.4, Mosaic's current deployment floor.
    uint32_t sdkVersion = 0x00110400U;
};

struct TranslatedMachOCarrierResult {
    loader::MachODylibBuildResult image;
};

class TranslatedMachOCarrierBuilder {
public:
    core::Status build(const TranslatedAOTDescription& description,
                       std::span<const uint8_t> code,
                       std::span<const uint8_t> guestPayload,
                       const TranslatedMachOCarrierOptions& options,
                       TranslatedMachOCarrierResult& out) const;

    /// Extended form used by dependency-graph carriers. `bridgeTable` is an
    /// immutable pre-launch runtime projection; an empty span preserves the
    /// original three-section carrier layout.
    core::Status build(const TranslatedAOTDescription& description,
                       std::span<const uint8_t> code,
                       std::span<const uint8_t> guestPayload,
                       std::span<const uint8_t> bridgeTable,
                       const TranslatedMachOCarrierOptions& options,
                       TranslatedMachOCarrierResult& out) const;
};

}  // namespace mosaic::dbt
