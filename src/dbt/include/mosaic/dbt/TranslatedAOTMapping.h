/*
 * Mosaic — read-only mapping for translated AOT artifacts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: zero-copy access to immutable translated code and guest payload.
 * Mapping is deliberately read-only; executable policy belongs to the runtime
 * or signed-native-image packager rather than the artifact reader.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

#include <mosaic/core/Status.h>
#include <mosaic/dbt/TranslatedAOT.h>

namespace mosaic::dbt {

class TranslatedAOTMapping {
public:
    TranslatedAOTMapping() = default;
    ~TranslatedAOTMapping();

    TranslatedAOTMapping(const TranslatedAOTMapping&) = delete;
    TranslatedAOTMapping& operator=(const TranslatedAOTMapping&) = delete;
    TranslatedAOTMapping(TranslatedAOTMapping&& other) noexcept;
    TranslatedAOTMapping& operator=(TranslatedAOTMapping&& other) noexcept;

    core::Status open(const std::string& path);
    void close() noexcept;

    bool isOpen() const { return mapping_ != nullptr; }
    const TranslatedAOTDescription& description() const { return description_; }
    std::span<const uint8_t> code() const;
    std::span<const uint8_t> guestPayload() const;
    std::span<const uint8_t> codeForBlock(
        const TranslatedAOTBlockDescriptor& block) const;
    const TranslatedAOTBlockDescriptor* findBlock(uint64_t guestPC) const;

private:
    void* mapping_ = nullptr;
    size_t mappingSize_ = 0;
    TranslatedAOTDescription description_;
};

}  // namespace mosaic::dbt
