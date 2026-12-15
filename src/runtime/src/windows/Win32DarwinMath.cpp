// Mosaic - shared Darwin libm compatibility semantics for Win32 providers.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32DarwinMath.h"
#if defined(_WIN32)
#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>
#include "Win32ProviderBridge.h"
#include "Win32ProviderMemory.h"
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
void setVectorDoublePair(exec::AArch64GuestServiceCallFrame& frame,
                         size_t index, double value) {
    std::memcpy(&frame.vectors[index][0], &value, sizeof(value));
    frame.vectors[index][1] = 0;
}
void setVectorFloatPair(exec::AArch64GuestServiceCallFrame& frame,
                        size_t index, float value) {
    uint64_t low = 0;
    std::memcpy(&low, &value, sizeof(value));
    frame.vectors[index][0] = low;
    frame.vectors[index][1] = 0;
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
    return symbol == "asin" || symbol == "acos" || symbol == "atan" ||
           symbol == "atan2" || symbol == "cos" || symbol == "exp" ||
           symbol == "exp2" || symbol == "fmod" || symbol == "hypot" ||
           symbol == "jn" || symbol == "yn" || symbol == "log" ||
           symbol == "log10" || symbol == "log2" || symbol == "pow" ||
           symbol == "remainder" || symbol == "sin" || symbol == "tan" ||
           symbol == "copysign" ||
           symbol == "fdim" || symbol == "nextafter" || symbol == "__exp10" ||
           symbol == "cbrt" || symbol == "__exp10f" || symbol == "__sincosf_stret" ||
           symbol == "__sincos_stret" || symbol == "modf" || symbol == "remquo" ||
           symbol == "lgamma_r" || symbol == "nanf" || symbol == "div" ||
           symbol == "acosf" || symbol == "acoshf" || symbol == "asinf" ||
           symbol == "asinhf" || symbol == "atanf" || symbol == "atan2f" ||
           symbol == "atanhf" || symbol == "cbrtf" || symbol == "copysignf" ||
           symbol == "cosf" || symbol == "coshf" || symbol == "erfcf" ||
           symbol == "erff" || symbol == "exp2f" || symbol == "expf" ||
           symbol == "expm1f" || symbol == "fdimf" || symbol == "fmodf" ||
           symbol == "hypotf" || symbol == "log10f" || symbol == "log1pf" ||
           symbol == "log2f" || symbol == "logbf" || symbol == "logf" ||
           symbol == "nextafterf" || symbol == "powf" || symbol == "remainderf" ||
           symbol == "remquof" || symbol == "sinf" || symbol == "sinhf" ||
           symbol == "tanf" || symbol == "tanhf" || symbol == "tgammaf" ||
           symbol == "lgammaf_r";
}
bool floatUnary(std::string_view symbol) {
    return symbol == "acosf" || symbol == "acoshf" || symbol == "asinf" ||
           symbol == "asinhf" || symbol == "atanf" || symbol == "atanhf" ||
           symbol == "cbrtf" || symbol == "cosf" || symbol == "coshf" ||
           symbol == "erfcf" || symbol == "erff" || symbol == "exp2f" ||
           symbol == "expf" || symbol == "expm1f" || symbol == "log10f" ||
           symbol == "log1pf" || symbol == "log2f" || symbol == "logbf" ||
           symbol == "logf" || symbol == "sinf" || symbol == "sinhf" ||
           symbol == "tanf" || symbol == "tanhf" || symbol == "tgammaf" ||
           symbol == "__exp10f";
}
bool floatBinary(std::string_view symbol) {
    return symbol == "atan2f" || symbol == "copysignf" || symbol == "fdimf" ||
           symbol == "fmodf" || symbol == "hypotf" || symbol == "nextafterf" ||
           symbol == "powf" || symbol == "remainderf";
}
bool doubleBinary(std::string_view symbol) {
    return symbol == "atan2" || symbol == "copysign" || symbol == "fdim" ||
           symbol == "fmod" || symbol == "hypot" || symbol == "nextafter" ||
           symbol == "pow" || symbol == "remainder";
}
bool doubleUnary(std::string_view symbol) {
    return symbol == "acos" || symbol == "asin" || symbol == "atan" ||
           symbol == "cbrt" || symbol == "cos" || symbol == "exp" ||
           symbol == "exp2" || symbol == "log" || symbol == "log10" ||
           symbol == "log2" || symbol == "sin" || symbol == "tan" ||
           symbol == "__exp10";
}
core::Status writeGuestInt(exec::AArch64GuestServiceCallFrame& frame,
                           uint64_t address, int value) {
    if (address == 0) return core::Status::ok();
    auto* bytes = writableGuestBytes(frame, address, sizeof(int));
    if (bytes == nullptr) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "math out-parameter is unmapped");
    }
    std::memcpy(bytes, &value, sizeof(value));
    return core::Status::ok();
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
        if (symbol == "div") {
            const int numerator = static_cast<int>(
                static_cast<int32_t>(frame.generalPurpose[0]));
            const int denominator = static_cast<int>(
                static_cast<int32_t>(frame.generalPurpose[1]));
            int quotient = 0;
            int remainder = 0;
            if (denominator != 0) {
                quotient = numerator / denominator;
                remainder = numerator % denominator;
            }
            const uint64_t packed =
                static_cast<uint64_t>(static_cast<uint32_t>(quotient)) |
                (static_cast<uint64_t>(static_cast<uint32_t>(remainder)) << 32);
            frame.generalPurpose[0] = packed;
            return core::Status::ok();
        }
        if (symbol == "__sincos_stret") {
            const double x = vectorDouble(frame, 0);
            setVectorDoublePair(frame, 0, std::sin(x));
            setVectorDoublePair(frame, 1, std::cos(x));
            return core::Status::ok();
        }
        if (symbol == "__sincosf_stret") {
            const float x = vectorFloat(frame, 0);
            setVectorFloatPair(frame, 0, std::sin(x));
            setVectorFloatPair(frame, 1, std::cos(x));
            return core::Status::ok();
        }
        if (symbol == "nanf") {
            setVectorFloat(frame, std::numeric_limits<float>::quiet_NaN());
            return core::Status::ok();
        }
        if (symbol == "modf") {
            double integral = 0.0;
            const double fraction = std::modf(vectorDouble(frame, 0), &integral);
            auto* out = writableGuestBytes(frame, frame.generalPurpose[0],
                                           sizeof(double));
            if (out == nullptr) {
                return core::Status::error(
                    core::StatusCode::InvalidFormat,
                    "modf integral out-parameter is unmapped");
            }
            std::memcpy(out, &integral, sizeof(integral));
            setVectorDouble(frame, fraction);
            return core::Status::ok();
        }
        if (symbol == "remquo") {
            int quotient = 0;
            const double result = std::remquo(
                vectorDouble(frame, 0), vectorDouble(frame, 1), &quotient);
            auto status = writeGuestInt(frame, frame.generalPurpose[0], quotient);
            if (!status) return status;
            setVectorDouble(frame, result);
            return core::Status::ok();
        }
        if (symbol == "remquof") {
            int quotient = 0;
            const float result = std::remquo(
                vectorFloat(frame, 0), vectorFloat(frame, 1), &quotient);
            auto status = writeGuestInt(frame, frame.generalPurpose[0], quotient);
            if (!status) return status;
            setVectorFloat(frame, result);
            return core::Status::ok();
        }
        if (symbol == "lgamma_r") {
            const double x = vectorDouble(frame, 0);
            const double gamma = std::tgamma(x);
            const int sign = std::signbit(gamma) ? -1 : 1;
            auto status = writeGuestInt(frame, frame.generalPurpose[0], sign);
            if (!status) return status;
            setVectorDouble(frame, std::lgamma(x));
            return core::Status::ok();
        }
        if (symbol == "lgammaf_r") {
            const float x = vectorFloat(frame, 0);
            const float gamma = std::tgamma(x);
            const int sign = std::signbit(gamma) ? -1 : 1;
            auto status = writeGuestInt(frame, frame.generalPurpose[0], sign);
            if (!status) return status;
            setVectorFloat(frame, std::lgamma(x));
            return core::Status::ok();
        }
        if (floatUnary(symbol)) {
            const float a = vectorFloat(frame, 0);
            float result = 0.0F;
            if (symbol == "acosf") result = std::acos(a);
            else if (symbol == "acoshf") result = std::acosh(a);
            else if (symbol == "asinf") result = std::asin(a);
            else if (symbol == "asinhf") result = std::asinh(a);
            else if (symbol == "atanf") result = std::atan(a);
            else if (symbol == "atanhf") result = std::atanh(a);
            else if (symbol == "cbrtf") result = std::cbrt(a);
            else if (symbol == "cosf") result = std::cos(a);
            else if (symbol == "coshf") result = std::cosh(a);
            else if (symbol == "erfcf") result = std::erfc(a);
            else if (symbol == "erff") result = std::erf(a);
            else if (symbol == "exp2f") result = std::exp2(a);
            else if (symbol == "expf") result = std::exp(a);
            else if (symbol == "expm1f") result = std::expm1(a);
            else if (symbol == "log10f") result = std::log10(a);
            else if (symbol == "log1pf") result = std::log1p(a);
            else if (symbol == "log2f") result = std::log2(a);
            else if (symbol == "logbf") result = std::logb(a);
            else if (symbol == "logf") result = std::log(a);
            else if (symbol == "sinf") result = std::sin(a);
            else if (symbol == "sinhf") result = std::sinh(a);
            else if (symbol == "tanf") result = std::tan(a);
            else if (symbol == "tanhf") result = std::tanh(a);
            else if (symbol == "__exp10f") result = std::pow(10.0F, a);
            else result = std::tgamma(a);
            setVectorFloat(frame, result);
            return core::Status::ok();
        }
        if (floatBinary(symbol)) {
            const float a = vectorFloat(frame, 0);
            const float b = vectorFloat(frame, 1);
            float result = 0.0F;
            if (symbol == "atan2f") result = std::atan2(a, b);
            else if (symbol == "copysignf") result = std::copysign(a, b);
            else if (symbol == "fdimf") result = std::fdim(a, b);
            else if (symbol == "fmodf") result = std::fmod(a, b);
            else if (symbol == "hypotf") result = std::hypot(a, b);
            else if (symbol == "nextafterf") result = std::nextafter(a, b);
            else if (symbol == "powf") result = std::pow(a, b);
            else result = std::remainder(a, b);
            setVectorFloat(frame, result);
            return core::Status::ok();
        }
        if (doubleUnary(symbol)) {
            const double a = vectorDouble(frame, 0);
            double result = 0.0;
            if (symbol == "acos") result = std::acos(a);
            else if (symbol == "asin") result = std::asin(a);
            else if (symbol == "atan") result = std::atan(a);
            else if (symbol == "cbrt") result = std::cbrt(a);
            else if (symbol == "cos") result = std::cos(a);
            else if (symbol == "exp") result = std::exp(a);
            else if (symbol == "exp2") result = std::exp2(a);
            else if (symbol == "log") result = std::log(a);
            else if (symbol == "log10") result = std::log10(a);
            else if (symbol == "log2") result = std::log2(a);
            else if (symbol == "sin") result = std::sin(a);
            else if (symbol == "tan") result = std::tan(a);
            else result = std::pow(10.0, a);
            setVectorDouble(frame, result);
            return core::Status::ok();
        }
        if (doubleBinary(symbol)) {
            const double a = vectorDouble(frame, 0);
            const double b = vectorDouble(frame, 1);
            double result = 0.0;
            if (symbol == "atan2") result = std::atan2(a, b);
            else if (symbol == "copysign") result = std::copysign(a, b);
            else if (symbol == "fdim") result = std::fdim(a, b);
            else if (symbol == "fmod") result = std::fmod(a, b);
            else if (symbol == "hypot") result = std::hypot(a, b);
            else if (symbol == "nextafter") result = std::nextafter(a, b);
            else if (symbol == "pow") result = std::pow(a, b);
            else result = std::remainder(a, b);
            setVectorDouble(frame, result);
            return core::Status::ok();
        }
        return core::Status::error(core::StatusCode::InternalError,
                                   "unclassified Darwin math symbol: " + symbol);
    }, guestAddress);
}
}  // namespace mosaic::runtime::detail
#endif
