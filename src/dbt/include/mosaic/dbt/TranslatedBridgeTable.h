/*
 * Mosaic — immutable translated runtime bridge table.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: compact executor-side projection of pre-launch external targets.
 * The table contains no resolver/codegen policy; it only records guest PCs,
 * host symbol identities and validated call-shape metadata selected before
 * guest launch.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/dbt/TranslatedBridgeABI.h>

namespace mosaic::dbt {

enum class TranslatedBridgeKind : uint8_t {
    FunctionImport = 1,
};

struct TranslatedBridgeRecord {
    TranslatedBridgeKind kind = TranslatedBridgeKind::FunctionImport;
    uint32_t importerIndex = 0;
    uint64_t guestPC = 0;
    std::string installName;
    std::string symbolName;
    TranslatedBridgeABI abi;
};

struct TranslatedBridgeTableData {
    std::vector<TranslatedBridgeRecord> records;
};

core::Status validateTranslatedBridgeABI(const TranslatedBridgeABI& abi);
core::Status validateTranslatedBridgeTable(
    const TranslatedBridgeTableData& table);

class TranslatedBridgeTable {
public:
    core::Status serialize(const TranslatedBridgeTableData& table,
                           std::vector<uint8_t>& bytes) const;

    core::Status parse(std::span<const uint8_t> bytes,
                       TranslatedBridgeTableData& table) const;
};

}  // namespace mosaic::dbt
