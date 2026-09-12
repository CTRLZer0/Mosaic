// Mosaic ? shared Darwin libm compatibility semantics for Win32 providers.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32DarwinMath.h"
#if defined(_WIN32)
#include <cmath>
#include <cstring>
#include <string>
#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>
#include "Win32ProviderBridge.h"
namespace mosaic::runtime::detail {
namespace {
std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}
double vectorDouble(const exec::AArch64GuestServiceCallFrame& frame, size_t index) {
    double value = 0.0;
    static_assert(sizeof(value) == sizeof(frame.vectors[index][0]));
    std::memcpy(&value, &frame.vectors[index][0], sizeof(value));
    return value;
}
void setVectorDouble(exec::AArch64GuestServiceCallFrame& frame, double value) {
    std::memcpy(&frame.vectors[0][0], &value, sizeof(value));
    frame.vectors[0][1] = 0;
}
bool supported(std::string_view symbol) {
    return symbol == "asin" || symbol == "atan2" || symbol == "cos" ||
           symbol == "exp2" || symbol == "hypot" || symbol == "log10" ||
           symbol == "pow" || symbol == "sin";
}
}  // namespace
core::Status bindWin32DarwinMathSymbol(
    std::string_view provider, std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress, bool& handled) {
    const std::string symbol(bareSymbol(symbolName));
    if (!supported(symbol)) {
        handled = false;
        guestAddress = 0;
        return core::Status::ok();
    }
    handled = true;
    return bindWin32ProviderCall(provider, symbolName, bridge, [symbol](auto& frame) {
        const double a = vectorDouble(frame, 0);
        double result = 0.0;
        if (symbol == "asin") result = std::asin(a);
        else if (symbol == "cos") result = std::cos(a);
        else if (symbol == "exp2") result = std::exp2(a);
        else if (symbol == "log10") result = std::log10(a);
        else if (symbol == "sin") result = std::sin(a);
        else {
            const double b = vectorDouble(frame, 1);
            if (symbol == "atan2") result = std::atan2(a, b);
            else if (symbol == "hypot") result = std::hypot(a, b);
            else if (symbol == "pow") result = std::pow(a, b);
        }
        setVectorDouble(frame, result);
        return core::Status::ok();
    }, guestAddress);
}
}  // namespace mosaic::runtime::detail
#endif
