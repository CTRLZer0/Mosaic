/*
 * Mosaic — translated bridge ABI catalog contracts.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/DarwinBridgeABI.h>

#include <cstdlib>
#include <iostream>
#include <string_view>

namespace {

void require(bool condition, std::string_view message) {
    if (condition) return;
    std::cerr << "failure: " << message << '\n';
    std::exit(1);
}

}  // namespace

int main() {
    using mosaic::exec::TranslatedBridgeCallingConvention;
    using mosaic::exec::TranslatedBridgeValueClass;
    using mosaic::exec::darwinBridgeABIForSymbol;
    using mosaic::exec::validTranslatedBridgeABI;

    const auto strlenABI = darwinBridgeABIForSymbol("_strlen");
    require(strlenABI.callingConvention ==
                TranslatedBridgeCallingConvention::DarwinC,
            "strlen uses the Darwin C bridge");    require(strlenABI.result == TranslatedBridgeValueClass::GPR &&
                strlenABI.argumentCount == 1 &&
                strlenABI.arguments[0] == TranslatedBridgeValueClass::GPR,
            "strlen preserves integer/pointer ABI classes");
    require(validTranslatedBridgeABI(strlenABI), "strlen ABI validates");

    const auto appMainABI = darwinBridgeABIForSymbol("_NSApplicationMain");
    require(appMainABI.callingConvention ==
                TranslatedBridgeCallingConvention::DarwinC &&
                appMainABI.result == TranslatedBridgeValueClass::GPR &&
                appMainABI.argumentCount == 2 &&
                appMainABI.arguments[0] == TranslatedBridgeValueClass::GPR &&
                appMainABI.arguments[1] == TranslatedBridgeValueClass::GPR,
            "NSApplicationMain preserves argc/argv Darwin C ABI");
    require(validTranslatedBridgeABI(appMainABI),
            "NSApplicationMain ABI validates");

    const auto openABI = darwinBridgeABIForSymbol("_open");
    require(openABI.variadic && openABI.argumentCount == 2,
            "open remains explicitly variadic");
    require(validTranslatedBridgeABI(openABI), "open ABI validates");

    const auto messageABI = darwinBridgeABIForSymbol("_objc_msgSend");
    require(messageABI.callingConvention ==
                TranslatedBridgeCallingConvention::DarwinObjectiveCMessage &&
                messageABI.runtimeSignature &&
                messageABI.result == TranslatedBridgeValueClass::Dynamic,
            "objc_msgSend requires selector-derived runtime signature");
    require(validTranslatedBridgeABI(messageABI), "Objective-C ABI validates");

    const auto unknown = darwinBridgeABIForSymbol("_mosaic_unknown_symbol");
    require(unknown.callingConvention ==
                TranslatedBridgeCallingConvention::Unspecified,
            "unknown symbols remain fail-closed");
    require(validTranslatedBridgeABI(unknown), "empty unknown ABI is valid");

    auto invalid = strlenABI;
    invalid.arguments[1] = TranslatedBridgeValueClass::GPR;
    require(!validTranslatedBridgeABI(invalid),
            "unused argument metadata is rejected");

    std::cout << "Translated bridge ABI contracts passed\n";
    return 0;
}
