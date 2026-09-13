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

    const auto absoluteTimeABI = darwinBridgeABIForSymbol("_CFAbsoluteTimeGetCurrent");
    require(absoluteTimeABI.callingConvention ==
                TranslatedBridgeCallingConvention::DarwinC &&
                absoluteTimeABI.result == TranslatedBridgeValueClass::FPR64 &&
                absoluteTimeABI.argumentCount == 0,
            "CFAbsoluteTimeGetCurrent preserves its floating-point return ABI");
    require(validTranslatedBridgeABI(absoluteTimeABI),
            "CFAbsoluteTimeGetCurrent ABI validates");

    const auto glGetStringABI = darwinBridgeABIForSymbol("_glGetString");
    require(glGetStringABI.result == TranslatedBridgeValueClass::GPR &&
                glGetStringABI.argumentCount == 1 &&
                glGetStringABI.arguments[0] == TranslatedBridgeValueClass::GPR,
            "glGetString preserves GLenum and pointer return ABI");
    require(validTranslatedBridgeABI(glGetStringABI), "glGetString ABI validates");

    const auto glGetIntegervABI = darwinBridgeABIForSymbol("_glGetIntegerv");
    require(glGetIntegervABI.result == TranslatedBridgeValueClass::Void &&
                glGetIntegervABI.argumentCount == 2,
            "glGetIntegerv preserves query/output pointer ABI");
    require(validTranslatedBridgeABI(glGetIntegervABI), "glGetIntegerv ABI validates");

    const auto cglChooseABI = darwinBridgeABIForSymbol("_CGLChoosePixelFormat");
    require(cglChooseABI.result == TranslatedBridgeValueClass::GPR &&
                cglChooseABI.argumentCount == 3,
            "CGLChoosePixelFormat preserves its Darwin C ABI");
    require(validTranslatedBridgeABI(cglChooseABI), "CGLChoosePixelFormat ABI validates");
    const auto cglOffscreenABI = darwinBridgeABIForSymbol("_CGLSetOffScreen");
    require(cglOffscreenABI.result == TranslatedBridgeValueClass::GPR &&
                cglOffscreenABI.argumentCount == 5,
            "CGLSetOffScreen preserves its five GPR arguments");
    require(validTranslatedBridgeABI(cglOffscreenABI), "CGLSetOffScreen ABI validates");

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

    for (const auto symbol : {"_objc_alloc_init", "_objc_claimAutoreleasedReturnValue",
                              "_objc_opt_class"}) {
        const auto abi = darwinBridgeABIForSymbol(symbol);
        require(abi.callingConvention == TranslatedBridgeCallingConvention::DarwinC &&
                    abi.result == TranslatedBridgeValueClass::GPR &&
                    abi.argumentCount == 1 &&
                    abi.arguments[0] == TranslatedBridgeValueClass::GPR,
                "modern Objective-C unary ABI is preserved");
        require(validTranslatedBridgeABI(abi), "modern Objective-C ABI validates");
    }
    const auto stackFailABI = darwinBridgeABIForSymbol("___stack_chk_fail");
    require(stackFailABI.result == TranslatedBridgeValueClass::Void &&
                stackFailABI.argumentCount == 0,
            "Darwin stack protector failure ABI is preserved");
    require(validTranslatedBridgeABI(stackFailABI), "stack protector ABI validates");
    const auto fwriteABI = darwinBridgeABIForSymbol("_fwrite");
    require(fwriteABI.result == TranslatedBridgeValueClass::GPR &&
                fwriteABI.argumentCount == 4,
            "fwrite preserves its four GPR arguments");
    require(validTranslatedBridgeABI(fwriteABI), "fwrite ABI validates");
    const auto fprintfABI = darwinBridgeABIForSymbol("_fprintf");
    require(fprintfABI.variadic && fprintfABI.argumentCount == 2,
            "fprintf remains explicitly variadic");
    require(validTranslatedBridgeABI(fprintfABI), "fprintf ABI validates");

    const auto secItemABI = darwinBridgeABIForSymbol("_SecItemCopyMatching");
    require(secItemABI.result == TranslatedBridgeValueClass::GPR &&
                secItemABI.argumentCount == 2 &&
                secItemABI.arguments[0] == TranslatedBridgeValueClass::GPR &&
                secItemABI.arguments[1] == TranslatedBridgeValueClass::GPR,
            "SecItemCopyMatching preserves query/result pointer ABI");
    require(validTranslatedBridgeABI(secItemABI),
            "SecItemCopyMatching ABI validates");

    const auto resolverInitABI = darwinBridgeABIForSymbol("_res_9_ninit");
    require(resolverInitABI.result == TranslatedBridgeValueClass::GPR &&
                resolverInitABI.argumentCount == 1,
            "res_9_ninit preserves the resolver-state pointer ABI");
    require(validTranslatedBridgeABI(resolverInitABI), "resolver init ABI validates");
    const auto resolverQueryABI = darwinBridgeABIForSymbol("_res_9_nmkquery");
    require(resolverQueryABI.result == TranslatedBridgeValueClass::GPR &&
                resolverQueryABI.argumentCount == 10,
            "res_9_nmkquery preserves all ten Darwin C arguments");
    require(validTranslatedBridgeABI(resolverQueryABI), "resolver query ABI validates");
    const auto getnameinfoABI = darwinBridgeABIForSymbol("_getnameinfo");
    require(getnameinfoABI.result == TranslatedBridgeValueClass::GPR &&
                getnameinfoABI.argumentCount == 7,
            "getnameinfo preserves its sockaddr and output-buffer ABI");
    require(validTranslatedBridgeABI(getnameinfoABI), "getnameinfo ABI validates");

    const auto mutationABI = darwinBridgeABIForSymbol("_objc_enumerationMutation");
    require(mutationABI.result == TranslatedBridgeValueClass::Void &&
                mutationABI.argumentCount == 1,
            "Objective-C enumeration mutation ABI is preserved");
    require(validTranslatedBridgeABI(mutationABI), "enumeration mutation ABI validates");

    const auto proxySettingsABI = darwinBridgeABIForSymbol("_CFNetworkCopySystemProxySettings");
    require(proxySettingsABI.result == TranslatedBridgeValueClass::GPR &&
                proxySettingsABI.argumentCount == 0,
            "CFNetworkCopySystemProxySettings preserves its no-argument ABI");
    require(validTranslatedBridgeABI(proxySettingsABI),
            "CFNetworkCopySystemProxySettings ABI validates");
    const auto pacABI = darwinBridgeABIForSymbol("_CFNetworkExecuteProxyAutoConfigurationURL");
    require(pacABI.result == TranslatedBridgeValueClass::GPR &&
                pacABI.argumentCount == 4,
            "CFNetwork PAC execution preserves its four GPR arguments");
    require(validTranslatedBridgeABI(pacABI), "CFNetwork PAC ABI validates");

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
