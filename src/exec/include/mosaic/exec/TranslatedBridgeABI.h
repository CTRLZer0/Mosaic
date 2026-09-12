/*
 * Mosaic — ISA-neutral translated guest-to-host ABI contract.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace mosaic::exec {

constexpr size_t kTranslatedBridgeMaximumArguments = 16U;

enum class TranslatedBridgeCallingConvention : uint8_t {
    Unspecified = 0,
    DarwinC = 1,
    DarwinObjectiveCMessage = 2,

    // Source-compatible aliases for the external MosaicX86-64 frontend.
    DarwinX86_64C = DarwinC,
    DarwinX86_64ObjectiveCMessage = DarwinObjectiveCMessage,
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
    std::array<TranslatedBridgeValueClass,
               kTranslatedBridgeMaximumArguments> arguments{};
    bool variadic = false;
    bool runtimeSignature = false;

    bool operator==(const TranslatedBridgeABI&) const = default;
};

bool validTranslatedBridgeABI(const TranslatedBridgeABI& abi) noexcept;

}  // namespace mosaic::exec
