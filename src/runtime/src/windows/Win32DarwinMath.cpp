// Mosaic - shared Darwin libm compatibility semantics for Win32 providers.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32DarwinMath.h"
#if defined(_WIN32)
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <utility>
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

struct SimdOp {
    std::string op;
    bool isFloat = false;
    bool binary = false;
    bool sincos = false;
};

bool isSimdUnaryOp(std::string_view op) {
    static constexpr std::string_view kOps[] = {
        "acos", "acosh", "asin", "asinh", "atan", "atanh", "cbrt",
        "cos", "cosh", "cospi", "erf", "erfc", "exp", "exp10", "exp2",
        "expm1", "lgamma", "log", "log10", "log1p", "log2", "sin",
        "sinh", "sinpi", "tan", "tanh", "tanpi", "tgamma"};
    for (const auto candidate : kOps)
        if (op == candidate) return true;
    return false;
}

bool isSimdBinaryOp(std::string_view op) {
    return op == "atan2" || op == "fmod" || op == "hypot" ||
           op == "nextafter" || op == "pow" || op == "remainder";
}

bool parseSimdOp(std::string_view symbol, SimdOp& out) {
    constexpr std::string_view kPrefix = "_simd_";
    if (!symbol.starts_with(kPrefix)) return false;
    std::string_view rest = symbol.substr(kPrefix.size());
    if (rest.ends_with("_d2")) {
        out.isFloat = false;
        rest.remove_suffix(3);
    } else if (rest.ends_with("_f4")) {
        out.isFloat = true;
        rest.remove_suffix(3);
    } else {
        return false;
    }
    out.op = std::string(rest);
    if (out.op == "sincos" || out.op == "sincospi") {
        out.sincos = true;
        out.binary = false;
        return true;
    }
    out.sincos = false;
    out.binary = isSimdBinaryOp(out.op);
    return out.binary || isSimdUnaryOp(out.op);
}

struct InvertSpec {
    bool isFloat = false;
    int size = 0;
};

bool parseInvertSpec(std::string_view symbol, InvertSpec& out) {
    constexpr std::string_view kPrefix = "__invert_";
    if (!symbol.starts_with(kPrefix)) return false;
    const auto rest = symbol.substr(kPrefix.size());
    if (rest.size() != 2) return false;
    if (rest[0] == 'f') out.isFloat = true;
    else if (rest[0] == 'd') out.isFloat = false;
    else return false;
    out.size = static_cast<int>(rest[1] - '0');
    return out.size >= 2 && out.size <= 4;
}

using Double2 = std::array<double, 2>;
using Float4 = std::array<float, 4>;
using Float2 = std::array<float, 2>;

Double2 loadDouble2(const exec::AArch64GuestServiceCallFrame& frame,
                    size_t index) {
    Double2 value{};
    std::memcpy(value.data(), frame.vectors[index].data(), 16);
    return value;
}
void storeDouble2(exec::AArch64GuestServiceCallFrame& frame, size_t index,
                  const Double2& value) {
    std::memcpy(frame.vectors[index].data(), value.data(), 16);
}
Float4 loadFloat4(const exec::AArch64GuestServiceCallFrame& frame,
                  size_t index) {
    Float4 value{};
    std::memcpy(value.data(), frame.vectors[index].data(), 16);
    return value;
}
void storeFloat4(exec::AArch64GuestServiceCallFrame& frame, size_t index,
                 const Float4& value) {
    std::memcpy(frame.vectors[index].data(), value.data(), 16);
}
Float2 loadFloat2(const exec::AArch64GuestServiceCallFrame& frame,
                  size_t index) {
    Float2 value{};
    std::memcpy(value.data(), frame.vectors[index].data(), 8);
    return value;
}
void storeFloat2(exec::AArch64GuestServiceCallFrame& frame, size_t index,
                 const Float2& value) {
    std::memcpy(frame.vectors[index].data(), value.data(), 8);
    frame.vectors[index][1] = 0;
}

double simdPi() {
    return 3.141592653589793238462643383279502884;
}

template <typename T>
T applySimdUnary(const std::string& op, T value) {
    const double x = static_cast<double>(value);
    const double pi = simdPi();
    if (op == "acos") return static_cast<T>(std::acos(x));
    if (op == "acosh") return static_cast<T>(std::acosh(x));
    if (op == "asin") return static_cast<T>(std::asin(x));
    if (op == "asinh") return static_cast<T>(std::asinh(x));
    if (op == "atan") return static_cast<T>(std::atan(x));
    if (op == "atanh") return static_cast<T>(std::atanh(x));
    if (op == "cbrt") return static_cast<T>(std::cbrt(x));
    if (op == "cos") return static_cast<T>(std::cos(x));
    if (op == "cosh") return static_cast<T>(std::cosh(x));
    if (op == "cospi") return static_cast<T>(std::cos(pi * x));
    if (op == "erf") return static_cast<T>(std::erf(x));
    if (op == "erfc") return static_cast<T>(std::erfc(x));
    if (op == "exp") return static_cast<T>(std::exp(x));
    if (op == "exp10") return static_cast<T>(std::pow(10.0, x));
    if (op == "exp2") return static_cast<T>(std::exp2(x));
    if (op == "expm1") return static_cast<T>(std::expm1(x));
    if (op == "lgamma") return static_cast<T>(std::lgamma(x));
    if (op == "log") return static_cast<T>(std::log(x));
    if (op == "log10") return static_cast<T>(std::log10(x));
    if (op == "log1p") return static_cast<T>(std::log1p(x));
    if (op == "log2") return static_cast<T>(std::log2(x));
    if (op == "sin") return static_cast<T>(std::sin(x));
    if (op == "sinpi") return static_cast<T>(std::sin(pi * x));
    if (op == "tan") return static_cast<T>(std::tan(x));
    if (op == "tanh") return static_cast<T>(std::tanh(x));
    if (op == "tanpi") return static_cast<T>(std::tan(pi * x));
    return static_cast<T>(std::tgamma(x));
}

template <typename T>
T applySimdBinary(const std::string& op, T left, T right) {
    const double a = static_cast<double>(left);
    const double b = static_cast<double>(right);
    if (op == "atan2") return static_cast<T>(std::atan2(a, b));
    if (op == "fmod") return static_cast<T>(std::fmod(a, b));
    if (op == "hypot") return static_cast<T>(std::hypot(a, b));
    if (op == "nextafter") return static_cast<T>(std::nextafter(a, b));
    if (op == "pow") return static_cast<T>(std::pow(a, b));
    return static_cast<T>(std::remainder(a, b));
}

template <typename T, size_t N>
bool invertMatrix(const T (&input)[N][N], T (&output)[N][N]) {
    double augmented[N][2 * N]{};
    for (size_t row = 0; row < N; ++row) {
        for (size_t column = 0; column < N; ++column) {
            augmented[row][column] = static_cast<double>(input[row][column]);
            augmented[row][N + column] = row == column ? 1.0 : 0.0;
        }
    }
    for (size_t column = 0; column < N; ++column) {
        size_t pivot = column;
        for (size_t row = column + 1; row < N; ++row) {
            if (std::fabs(augmented[row][column]) >
                std::fabs(augmented[pivot][column]))
                pivot = row;
        }
        if (augmented[pivot][column] == 0.0) return false;
        if (pivot != column) {
            for (size_t index = 0; index < 2 * N; ++index)
                std::swap(augmented[pivot][index], augmented[column][index]);
        }
        const double divisor = augmented[column][column];
        for (size_t index = 0; index < 2 * N; ++index)
            augmented[column][index] /= divisor;
        for (size_t row = 0; row < N; ++row) {
            if (row == column) continue;
            const double factor = augmented[row][column];
            if (factor == 0.0) continue;
            for (size_t index = 0; index < 2 * N; ++index)
                augmented[row][index] -= factor * augmented[column][index];
        }
    }
    for (size_t row = 0; row < N; ++row)
        for (size_t column = 0; column < N; ++column)
            output[row][column] =
                static_cast<T>(augmented[row][N + column]);
    return true;
}

template <typename T, size_t N>
void fillSingular(T (&matrix)[N][N]) {
    const T value = std::numeric_limits<T>::quiet_NaN();
    for (size_t row = 0; row < N; ++row)
        for (size_t column = 0; column < N; ++column)
            matrix[row][column] = value;
}

core::Status applyInvert(
    exec::AArch64GuestServiceCallFrame& frame, const InvertSpec& spec) {
    if (spec.size == 2 && spec.isFloat) {
        Float2 columns[2] = {loadFloat2(frame, 0), loadFloat2(frame, 1)};
        float input[2][2] = {{columns[0][0], columns[1][0]},
                             {columns[0][1], columns[1][1]}};
        float output[2][2]{};
        if (!invertMatrix<float, 2>(input, output)) fillSingular(output);
        storeFloat2(frame, 0, {output[0][0], output[1][0]});
        storeFloat2(frame, 1, {output[0][1], output[1][1]});
        return core::Status::ok();
    }
    if (spec.size == 2 && !spec.isFloat) {
        Double2 columns[2] = {loadDouble2(frame, 0), loadDouble2(frame, 1)};
        double input[2][2] = {{columns[0][0], columns[1][0]},
                              {columns[0][1], columns[1][1]}};
        double output[2][2]{};
        if (!invertMatrix<double, 2>(input, output)) fillSingular(output);
        storeDouble2(frame, 0, {output[0][0], output[1][0]});
        storeDouble2(frame, 1, {output[0][1], output[1][1]});
        return core::Status::ok();
    }
    if (spec.size == 3 && spec.isFloat) {
        Float4 columns[3] = {loadFloat4(frame, 0), loadFloat4(frame, 1),
                             loadFloat4(frame, 2)};
        float input[3][3]{};
        for (size_t row = 0; row < 3; ++row)
            for (size_t column = 0; column < 3; ++column)
                input[row][column] = columns[column][row];
        float output[3][3]{};
        if (!invertMatrix<float, 3>(input, output)) fillSingular(output);
        for (size_t column = 0; column < 3; ++column) {
            Float4 value{};
            for (size_t row = 0; row < 3; ++row)
                value[row] = output[row][column];
            storeFloat4(frame, column, value);
        }
        return core::Status::ok();
    }
    if (spec.size == 4 && spec.isFloat) {
        Float4 columns[4] = {loadFloat4(frame, 0), loadFloat4(frame, 1),
                             loadFloat4(frame, 2), loadFloat4(frame, 3)};
        float input[4][4]{};
        for (size_t row = 0; row < 4; ++row)
            for (size_t column = 0; column < 4; ++column)
                input[row][column] = columns[column][row];
        float output[4][4]{};
        if (!invertMatrix<float, 4>(input, output)) fillSingular(output);
        for (size_t column = 0; column < 4; ++column) {
            Float4 value{};
            for (size_t row = 0; row < 4; ++row)
                value[row] = output[row][column];
            storeFloat4(frame, column, value);
        }
        return core::Status::ok();
    }
    const uint64_t inputPointer = frame.generalPurpose[0];
    const uint64_t outputPointer = frame.indirectResult;
    if (inputPointer == 0 || outputPointer == 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "simd matrix pointer is null");
    }
    if (!spec.isFloat && (spec.size == 3 || spec.size == 4)) {
        const size_t bytes =
            static_cast<size_t>(spec.size) * 4 * sizeof(double);
        const auto* inputBytes = readableGuestBytes(frame, inputPointer, bytes);
        if (inputBytes == nullptr) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "simd matrix input is not readable");
        }
        double columns[4][4]{};
        for (int column = 0; column < spec.size; ++column)
            std::memcpy(columns[column], inputBytes + column * 4 * sizeof(double),
                        4 * sizeof(double));
        double input[4][4]{};
        for (int row = 0; row < spec.size; ++row)
            for (int column = 0; column < spec.size; ++column)
                input[row][column] = columns[column][row];
        double output[4][4]{};
        bool ok = true;
        if (spec.size == 3) {
            double in3[3][3]{};
            double out3[3][3]{};
            for (int r = 0; r < 3; ++r)
                for (int c = 0; c < 3; ++c) in3[r][c] = input[r][c];
            ok = invertMatrix<double, 3>(in3, out3);
            if (!ok) fillSingular(out3);
            for (int r = 0; r < 3; ++r)
                for (int c = 0; c < 3; ++c) output[r][c] = out3[r][c];
        } else {
            ok = invertMatrix<double, 4>(input, output);
            if (!ok) fillSingular(output);
        }
        auto* outputBytes = writableGuestBytes(frame, outputPointer, bytes);
        if (outputBytes == nullptr) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "simd matrix output is not writable");
        }
        for (int column = 0; column < spec.size; ++column) {
            double values[4]{};
            for (int row = 0; row < spec.size; ++row)
                values[row] = output[row][column];
            std::memcpy(outputBytes + column * 4 * sizeof(double), values,
                        4 * sizeof(double));
        }
        frame.generalPurpose[0] = outputPointer;
        return core::Status::ok();
    }
    return core::Status::error(core::StatusCode::InternalError,
                               "unsupported simd matrix inversion");
}

core::Status applySimdOp(
    exec::AArch64GuestServiceCallFrame& frame, const SimdOp& spec) {
    if (spec.sincos) {
        const uint64_t sinPointer = frame.generalPurpose[0];
        const uint64_t cosPointer = frame.generalPurpose[1];
        auto* sinBytes = writableGuestBytes(frame, sinPointer, 16);
        auto* cosBytes = writableGuestBytes(frame, cosPointer, 16);
        if (sinBytes == nullptr || cosBytes == nullptr) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "simd sincos output is not writable");
        }
        const double pi = simdPi();
        if (spec.isFloat) {
            const Float4 input = loadFloat4(frame, 0);
            Float4 sinValue{};
            Float4 cosValue{};
            for (size_t index = 0; index < 4; ++index) {
                const double x = static_cast<double>(input[index]);
                if (spec.op == "sincospi") {
                    sinValue[index] = static_cast<float>(std::sin(pi * x));
                    cosValue[index] = static_cast<float>(std::cos(pi * x));
                } else {
                    sinValue[index] = static_cast<float>(std::sin(x));
                    cosValue[index] = static_cast<float>(std::cos(x));
                }
            }
            std::memcpy(sinBytes, sinValue.data(), 16);
            std::memcpy(cosBytes, cosValue.data(), 16);
        } else {
            const Double2 input = loadDouble2(frame, 0);
            Double2 sinValue{};
            Double2 cosValue{};
            for (size_t index = 0; index < 2; ++index) {
                const double x = input[index];
                if (spec.op == "sincospi") {
                    sinValue[index] = std::sin(pi * x);
                    cosValue[index] = std::cos(pi * x);
                } else {
                    sinValue[index] = std::sin(x);
                    cosValue[index] = std::cos(x);
                }
            }
            std::memcpy(sinBytes, sinValue.data(), 16);
            std::memcpy(cosBytes, cosValue.data(), 16);
        }
        return core::Status::ok();
    }
    if (spec.isFloat) {
        Float4 left = loadFloat4(frame, 0);
        Float4 result{};
        if (spec.binary) {
            const Float4 right = loadFloat4(frame, 1);
            for (size_t index = 0; index < 4; ++index)
                result[index] =
                    applySimdBinary(spec.op, left[index], right[index]);
        } else {
            for (size_t index = 0; index < 4; ++index)
                result[index] = applySimdUnary(spec.op, left[index]);
        }
        storeFloat4(frame, 0, result);
    } else {
        Double2 left = loadDouble2(frame, 0);
        Double2 result{};
        if (spec.binary) {
            const Double2 right = loadDouble2(frame, 1);
            for (size_t index = 0; index < 2; ++index)
                result[index] =
                    applySimdBinary(spec.op, left[index], right[index]);
        } else {
            for (size_t index = 0; index < 2; ++index)
                result[index] = applySimdUnary(spec.op, left[index]);
        }
        storeDouble2(frame, 0, result);
    }
    return core::Status::ok();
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
    SimdOp simd;
    if (parseSimdOp(symbol, simd)) return true;
    InvertSpec invert;
    if (parseInvertSpec(symbol, invert)) return true;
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
           symbol == "lgamma_r" || symbol == "nanf" || symbol == "nan" ||
           symbol == "div" || symbol == "ceil" || symbol == "floor" ||
           symbol == "scalbn" || symbol == "scalbnf" || symbol == "frexpf" ||
           symbol == "ldexpf" || symbol == "j0" || symbol == "j1" ||
           symbol == "y0" || symbol == "y1" ||
           symbol == "sqrt" || symbol == "trunc" ||
           symbol == "acosh" || symbol == "asinh" || symbol == "atanh" ||
           symbol == "cosh" || symbol == "sinh" || symbol == "tanh" ||
           symbol == "erf" || symbol == "erfc" || symbol == "expm1" ||
           symbol == "log1p" || symbol == "logb" || symbol == "lgamma" ||
           symbol == "tgamma" ||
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
    return symbol == "sqrt" || symbol == "trunc" ||
           symbol == "acosh" || symbol == "asinh" || symbol == "atanh" ||
           symbol == "cosh" || symbol == "sinh" || symbol == "tanh" ||
           symbol == "erf" || symbol == "erfc" || symbol == "expm1" ||
           symbol == "log1p" || symbol == "logb" || symbol == "lgamma" ||
           symbol == "tgamma" ||
           symbol == "acos" || symbol == "asin" || symbol == "atan" ||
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
        SimdOp simd;
        if (parseSimdOp(symbol, simd)) return applySimdOp(frame, simd);
        InvertSpec invert;
        if (parseInvertSpec(symbol, invert)) return applyInvert(frame, invert);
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
        if (symbol == "nan") {
            setVectorDouble(frame, std::numeric_limits<double>::quiet_NaN());
            return core::Status::ok();
        }
        if (symbol == "ceil" || symbol == "floor") {
            const double x = vectorDouble(frame, 0);
            setVectorDouble(frame, symbol == "ceil" ? std::ceil(x) : std::floor(x));
            return core::Status::ok();
        }
        if (symbol == "j0" || symbol == "j1" || symbol == "y0" || symbol == "y1") {
            const double x = vectorDouble(frame, 0);
            double result = 0.0;
            if (symbol == "j0") result = std::cyl_bessel_j(0.0, x);
            else if (symbol == "j1") result = std::cyl_bessel_j(1.0, x);
            else if (symbol == "y0") result = std::cyl_neumann(0.0, x);
            else result = std::cyl_neumann(1.0, x);
            setVectorDouble(frame, result);
            return core::Status::ok();
        }
        if (symbol == "scalbn") {
            const int exponent = static_cast<int>(frame.generalPurpose[0]);
            setVectorDouble(frame, std::scalbn(vectorDouble(frame, 0), exponent));
            return core::Status::ok();
        }
        if (symbol == "scalbnf" || symbol == "ldexpf") {
            const int exponent = static_cast<int>(frame.generalPurpose[0]);
            const float x = vectorFloat(frame, 0);
            setVectorFloat(frame, symbol == "scalbnf"
                ? std::scalbnf(x, exponent) : std::ldexpf(x, exponent));
            return core::Status::ok();
        }
        if (symbol == "frexpf") {
            const float x = vectorFloat(frame, 0);
            int exponent = 0;
            const float fraction = std::frexpf(x, &exponent);
            auto status = writeGuestInt(frame, frame.generalPurpose[0], exponent);
            if (!status) return status;
            setVectorFloat(frame, fraction);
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
            if (symbol == "sqrt") result = std::sqrt(a);
            else if (symbol == "trunc") result = std::trunc(a);
            else if (symbol == "acosh") result = std::acosh(a);
            else if (symbol == "asinh") result = std::asinh(a);
            else if (symbol == "atanh") result = std::atanh(a);
            else if (symbol == "cosh") result = std::cosh(a);
            else if (symbol == "sinh") result = std::sinh(a);
            else if (symbol == "tanh") result = std::tanh(a);
            else if (symbol == "erf") result = std::erf(a);
            else if (symbol == "erfc") result = std::erfc(a);
            else if (symbol == "expm1") result = std::expm1(a);
            else if (symbol == "log1p") result = std::log1p(a);
            else if (symbol == "logb") result = std::logb(a);
            else if (symbol == "lgamma") result = std::lgamma(a);
            else if (symbol == "tgamma") result = std::tgamma(a);
            else if (symbol == "acos") result = std::acos(a);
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
