/*
 * Mosaic — translated host-bridge ABI contract.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: architecture-neutral call-shape metadata carried beside immutable
 * translated import targets. Value classes describe calling-convention
 * placement only; pointer ownership/address translation remains bridge policy.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace mosaic::dbt {

constexpr size_t kTranslatedBridgeMaximumArguments = 8U;

enum class TranslatedBridgeCallingConvention : uint8_t {
    Unspecified = 0,
    DarwinX86_64C = 1,
    DarwinX86_64ObjectiveCMessage = 2,
};

enum class TranslatedBridgeValueClass : uint8_t {
    Unknown = 0,
    Void = 1,
    GPR = 2,
    FPR32 = 3,
    FPR64 = 4,
    Vector128 = 5,
    Aggregate = 6,
    Dynamic = 7,
};

struct TranslatedBridgeABI {
    TranslatedBridgeCallingConvention callingConvention =
        TranslatedBridgeCallingConvention::Unspecified;
    TranslatedBridgeValueClass result = TranslatedBridgeValueClass::Unknown;
    uint8_t argumentCount = 0;
    std::array<TranslatedBridgeValueClass, kTranslatedBridgeMaximumArguments>
        arguments{};
    bool variadic = false;
    bool runtimeSignature = false;

    bool operator==(const TranslatedBridgeABI&) const = default;
};

}  // namespace mosaic::dbt
