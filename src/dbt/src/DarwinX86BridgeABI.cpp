/*
 * Mosaic — Darwin x86-64 translated bridge ABI catalog.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/dbt/DarwinX86BridgeABI.h>

#include <initializer_list>
#include <string_view>

namespace mosaic::dbt {
namespace {

using Value = TranslatedBridgeValueClass;

std::string_view canonicalSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}

TranslatedBridgeABI cABI(Value result,
                         std::initializer_list<Value> arguments,
                         bool variadic = false) {
    TranslatedBridgeABI abi;
    if (arguments.size() > abi.arguments.size()) return abi;
    abi.callingConvention = TranslatedBridgeCallingConvention::DarwinX86_64C;
    abi.result = result;
    abi.argumentCount = static_cast<uint8_t>(arguments.size());
    abi.variadic = variadic;
    size_t index = 0;
    for (const auto argument : arguments) abi.arguments[index++] = argument;
    return abi;
}

TranslatedBridgeABI objcMessageABI() {
    TranslatedBridgeABI abi;
    abi.callingConvention =
        TranslatedBridgeCallingConvention::DarwinX86_64ObjectiveCMessage;
    abi.result = Value::Dynamic;
    abi.argumentCount = 2;
    abi.arguments[0] = Value::GPR;
    abi.arguments[1] = Value::GPR;
    abi.runtimeSignature = true;
    return abi;
}

}  // namespace

TranslatedBridgeABI darwinX86BridgeABIForSymbol(std::string_view symbolName) {
    const auto symbol = canonicalSymbol(symbolName);

    // objc_msgSend is intentionally modeled as a runtime-signature transition.
    // The selector-specific return/argument classes come from Mosaic's existing
    // Objective-C ABI catalog rather than from a guessed universal prototype.
    if (symbol == "objc_msgSend") return objcMessageABI();

    if (symbol == "strlen") return cABI(Value::GPR, {Value::GPR});
    if (symbol == "strcmp") return cABI(Value::GPR, {Value::GPR, Value::GPR});
    if (symbol == "strncmp") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "memcmp") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "memcpy" || symbol == "memmove" || symbol == "memset") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "bzero") return cABI(Value::Void, {Value::GPR, Value::GPR});

    if (symbol == "malloc") return cABI(Value::GPR, {Value::GPR});
    if (symbol == "calloc") return cABI(Value::GPR, {Value::GPR, Value::GPR});
    if (symbol == "realloc") return cABI(Value::GPR, {Value::GPR, Value::GPR});
    if (symbol == "free") return cABI(Value::Void, {Value::GPR});
    if (symbol == "abort") return cABI(Value::Void, {});

    if (symbol == "getpid" || symbol == "getppid" || symbol == "getuid" ||
        symbol == "geteuid" || symbol == "getgid" || symbol == "getegid") {
        return cABI(Value::GPR, {});
    }
    if (symbol == "close") return cABI(Value::GPR, {Value::GPR});
    if (symbol == "read" || symbol == "write") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "open") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR}, true);
    }
    if (symbol == "lseek") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "mmap") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR,
                     Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "munmap") return cABI(Value::GPR, {Value::GPR, Value::GPR});
    if (symbol == "mprotect") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }

    if (symbol == "objc_retain" || symbol == "objc_autorelease" ||
        symbol == "objc_autoreleaseReturnValue" ||
        symbol == "objc_retainAutoreleasedReturnValue") {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbol == "objc_release") return cABI(Value::Void, {Value::GPR});
    if (symbol == "sel_registerName" || symbol == "objc_getClass" ||
        symbol == "objc_lookUpClass") {
        return cABI(Value::GPR, {Value::GPR});
    }

    return {};
}

}  // namespace mosaic::dbt
