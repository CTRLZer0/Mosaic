/*
 * Mosaic — ISA-neutral translated bridge ABI validation.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/TranslatedBridgeABI.h>

namespace mosaic::exec {
namespace {

bool validValueClass(TranslatedBridgeValueClass value) noexcept {
    switch (value) {
        case TranslatedBridgeValueClass::Unknown:
        case TranslatedBridgeValueClass::Void:
        case TranslatedBridgeValueClass::GPR:
        case TranslatedBridgeValueClass::FPR32:
        case TranslatedBridgeValueClass::FPR64:
        case TranslatedBridgeValueClass::Vector128:
        case TranslatedBridgeValueClass::Aggregate:
        case TranslatedBridgeValueClass::Dynamic:
            return true;
    }
    return false;
}

}  // namespace

bool validTranslatedBridgeABI(const TranslatedBridgeABI& abi) noexcept {
    if (abi.argumentCount > abi.arguments.size() || !validValueClass(abi.result)) {
        return false;
    }

    for (size_t index = 0; index < abi.arguments.size(); ++index) {
        const auto value = abi.arguments[index];
        if (index >= abi.argumentCount) {
            if (value != TranslatedBridgeValueClass::Unknown) return false;
            continue;
        }
        if (!validValueClass(value) || value == TranslatedBridgeValueClass::Unknown ||
            value == TranslatedBridgeValueClass::Void ||
            value == TranslatedBridgeValueClass::Dynamic) {
            return false;
        }
    }

    switch (abi.callingConvention) {
        case TranslatedBridgeCallingConvention::Unspecified:
            return abi.result == TranslatedBridgeValueClass::Unknown &&
                   abi.argumentCount == 0 && !abi.variadic && !abi.runtimeSignature;
        case TranslatedBridgeCallingConvention::DarwinC:
            return abi.result != TranslatedBridgeValueClass::Unknown &&
                   abi.result != TranslatedBridgeValueClass::Dynamic &&
                   !abi.runtimeSignature;
        case TranslatedBridgeCallingConvention::DarwinObjectiveCMessage:
            return abi.runtimeSignature && !abi.variadic &&
                   abi.result == TranslatedBridgeValueClass::Dynamic &&
                   abi.argumentCount == 2 &&
                   abi.arguments[0] == TranslatedBridgeValueClass::GPR &&
                   abi.arguments[1] == TranslatedBridgeValueClass::GPR;
    }
    return false;
}

}  // namespace mosaic::exec
