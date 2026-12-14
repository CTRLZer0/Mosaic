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
float vectorFloat(const exec::AArch64GuestServiceCallFrame& frame, size_t index) {
    float value = 0.0F;
    std::memcpy(&value, &frame.vectors[index][0], sizeof(value));
    return value;
}
void setVectorFloat(exec::AArch64GuestServiceCallFrame& frame, float value) {
    uint64_t low = 0;
    std::memcpy(&low, &value, sizeof(value));
    frame.vectors[0][0] = low;
    frame.vectors[0][1] = 0;
}
bool supported(std::string_view symbol) {
    return symbol == "asin" || symbol == "atan2" || symbol == "cos" ||
           symbol == "exp" || symbol == "exp2" || symbol == "fmod" ||
           symbol == "hypot" || symbol == "jn" || symbol == "log" ||
           symbol == "log10" || symbol == "log2" || symbol == "pow" ||
           symbol == "remainder" || symbol == "sin" || symbol == "yn" ||
           symbol == "cosf" || symbol == "exp2f" || symbol == "expf" ||
           symbol == "fmodf" || symbol == "log10f" || symbol == "log2f" ||
           symbol == "logf" || symbol == "remainderf" || symbol == "sinf";
}
bool floatUnary(std::string_view symbol) {
    return symbol == "cosf" || symbol == "exp2f" || symbol == "expf" ||
           symbol == "log10f" || symbol == "log2f" || symbol == "logf" ||
           symbol == "sinf";
}
bool floatBinary(std::string_view symbol) {
    return symbol == "fmodf" || symbol == "remainderf";
}
bool doubleBinary(std::string_view symbol) {
    return symbol == "atan2" || symbol == "fmod" || symbol == "hypot" ||
           symbol == "pow" || symbol == "remainder";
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
        if (symbol == "jn" || symbol == "yn") {
            const int order = static_cast<int>(frame.generalPurpose[0]);
            const double x = vectorDouble(frame, 0);
            const double result = symbol == "jn"
                ? std::cyl_bessel_j(static_cast<double>(order), x)
                : std::cyl_neumann(static_cast<double>(order), x);
            setVectorDouble(frame, result);
            return core::Status::ok();
        }
        if (floatUnary(symbol)) {
            const float a = vectorFloat(frame, 0);
            float result = 0.0F;
            if (symbol == "cosf") result = std::cos(a);
            else if (symbol == "exp2f") result = std::exp2(a);
            else if (symbol == "expf") result = std::exp(a);
            else if (symbol == "log10f") result = std::log10(a);
            else if (symbol == "log2f") result = std::log2(a);
            else if (symbol == "logf") result = std::log(a);
            else result = std::sin(a);
            setVectorFloat(frame, result);
            return core::Status::ok();
        }
        if (floatBinary(symbol)) {
            const float a = vectorFloat(frame, 0);
            const float b = vectorFloat(frame, 1);
            const float result = symbol == "fmodf"
                ? std::fmod(a, b) : std::remainder(a, b);
            setVectorFloat(frame, result);
            return core::Status::ok();
        }
        const double a = vectorDouble(frame, 0);
        double result = 0.0;
        if (symbol == "asin") result = std::asin(a);
        else if (symbol == "cos") result = std::cos(a);
        else if (symbol == "exp") result = std::exp(a);
        else if (symbol == "exp2") result = std::exp2(a);
        else if (symbol == "log") result = std::log(a);
        else if (symbol == "log10") result = std::log10(a);
        else if (symbol == "log2") result = std::log2(a);
        else if (symbol == "sin") result = std::sin(a);
        else {
            const double b = vectorDouble(frame, 1);
            if (symbol == "atan2") result = std::atan2(a, b);
            else if (symbol == "fmod") result = std::fmod(a, b);
            else if (symbol == "hypot") result = std::hypot(a, b);
            else if (symbol == "pow") result = std::pow(a, b);
            else result = std::remainder(a, b);
        }
        setVectorDouble(frame, result);
        return core::Status::ok();
    }, guestAddress);
}
}  // namespace mosaic::runtime::detail
#endif
