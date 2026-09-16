// Mosaic — typed Win32 dispatch for the desktop OpenGL 1.x M8 surface.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32OpenGLLegacyDispatch.h"
#include "Win32OpenGLGuestPolicy.h"
#include "Win32ProviderMemory.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <GL/gl.h>

#include <cstring>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>

#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/exec/TranslatedBridgeABI.h>
#include <mosaic/graphics/OpenGLFacade.h>

namespace mosaic::runtime::detail {
namespace {

struct ArgumentCursor {
    size_t gpr = 0;
    size_t fpr = 0;
    size_t stackOffset = 0;
};

thread_local Win32OpenGLGuestPolicyState legacyGuestPolicyState;

const uint8_t* guestBytes(
    const exec::AArch64GuestServiceCallFrame& frame,
    uint64_t address, size_t size, exec::GuestMemoryAccess required) {
    if (address == 0 || size == 0) return nullptr;
    if (required == exec::GuestMemoryAccess::Read) {
        return readableGuestBytes(frame, address, size);
    }
    if (required == exec::GuestMemoryAccess::Write) {
        return writableGuestBytes(frame, address, size);
    }
    return nullptr;
}

bool readStackSlot(const exec::AArch64GuestServiceCallFrame& frame,
                   ArgumentCursor& cursor, void* output, size_t size) {
    const auto* bytes = guestBytes(frame, frame.stackPointer + cursor.stackOffset,
                                   8, exec::GuestMemoryAccess::Read);
    if (bytes == nullptr || size > 8) return false;
    std::memcpy(output, bytes, size);
    cursor.stackOffset += 8;
    return true;
}
bool readIntegerBits(const exec::AArch64GuestServiceCallFrame& frame,
                     ArgumentCursor& cursor, uint64_t& value) {
    if (cursor.gpr < frame.generalPurpose.size()) {
        value = frame.generalPurpose[cursor.gpr++];
        return true;
    }
    cursor.gpr = frame.generalPurpose.size();
    return readStackSlot(frame, cursor, &value, sizeof(value));
}

template <typename T>
bool readFloating(const exec::AArch64GuestServiceCallFrame& frame,
                  ArgumentCursor& cursor, T& value) {
    static_assert(std::is_same_v<T, float> || std::is_same_v<T, double>);
    if (cursor.fpr < frame.vectors.size()) {
        std::memcpy(&value, &frame.vectors[cursor.fpr++][0], sizeof(value));
        return true;
    }
    cursor.fpr = frame.vectors.size();
    return readStackSlot(frame, cursor, &value, sizeof(value));
}

template <typename Pointer>
bool translateGuestPointer(const exec::AArch64GuestServiceCallFrame& frame,
                           uint64_t address, Pointer& value) {
    static_assert(std::is_pointer_v<Pointer>);
    if (address == 0) {
        value = nullptr;
        return true;
    }
    using Pointee = std::remove_pointer_t<Pointer>;
    constexpr auto required = std::is_const_v<Pointee>
        ? exec::GuestMemoryAccess::Read
        : exec::GuestMemoryAccess::Write;
    const auto* bytes = guestBytes(frame, address, 1, required);
    if (bytes == nullptr) return false;
    value = reinterpret_cast<Pointer>(const_cast<uint8_t*>(bytes));
    return true;
}

template <typename T>
bool readArgument(const exec::AArch64GuestServiceCallFrame& frame,
                  ArgumentCursor& cursor, T& value) {
    using Value = std::remove_cv_t<T>;
    if constexpr (std::is_same_v<Value, float> || std::is_same_v<Value, double>) {
        return readFloating(frame, cursor, value);
    } else if constexpr (std::is_pointer_v<Value>) {
        uint64_t address = 0;
        return readIntegerBits(frame, cursor, address) &&
               translateGuestPointer(frame, address, value);
    } else if constexpr (std::is_integral_v<Value> || std::is_enum_v<Value>) {
        uint64_t raw = 0;
        if (!readIntegerBits(frame, cursor, raw)) return false;
        value = static_cast<Value>(raw);
        return true;
    } else {
        return false;
    }
}
template <size_t Index = 0, typename... Args>
bool readArguments(const exec::AArch64GuestServiceCallFrame& frame,
                   ArgumentCursor& cursor, std::tuple<Args...>& values) {
    if constexpr (Index == sizeof...(Args)) {
        return true;
    } else {
        if (!readArgument(frame, cursor, std::get<Index>(values))) return false;
        return readArguments<Index + 1>(frame, cursor, values);
    }
}

template <typename T>
constexpr exec::TranslatedBridgeValueClass valueClass() {
    using Value = std::remove_cv_t<T>;
    if constexpr (std::is_void_v<Value>) {
        return exec::TranslatedBridgeValueClass::Void;
    } else if constexpr (std::is_same_v<Value, float>) {
        return exec::TranslatedBridgeValueClass::FPR32;
    } else if constexpr (std::is_same_v<Value, double>) {
        return exec::TranslatedBridgeValueClass::FPR64;
    } else if constexpr (std::is_pointer_v<Value> || std::is_integral_v<Value> ||
                         std::is_enum_v<Value>) {
        return exec::TranslatedBridgeValueClass::GPR;
    } else {
        return exec::TranslatedBridgeValueClass::Unknown;
    }
}
template <typename Return, typename... Args>
exec::TranslatedBridgeABI makeABI() {
    static_assert(sizeof...(Args) <= exec::kTranslatedBridgeMaximumArguments);
    exec::TranslatedBridgeABI abi;
    abi.callingConvention = exec::TranslatedBridgeCallingConvention::DarwinC;
    abi.result = valueClass<Return>();
    abi.argumentCount = static_cast<uint8_t>(sizeof...(Args));
    size_t index = 0;
    ((abi.arguments[index++] = valueClass<Args>()), ...);
    return abi;
}

template <typename Return>
void writeReturn(exec::AArch64GuestServiceCallFrame& frame, Return value) {
    using Value = std::remove_cv_t<Return>;
    static_assert(!std::is_pointer_v<Value>,
                  "legacy GL pointer returns require explicit guest publication");
    if constexpr (std::is_same_v<Value, float> || std::is_same_v<Value, double>) {
        std::memcpy(&frame.vectors[0][0], &value, sizeof(value));
        if constexpr (sizeof(value) < sizeof(frame.vectors[0][0])) {
            uint64_t low = 0;
            std::memcpy(&low, &value, sizeof(value));
            frame.vectors[0][0] = low;
        }
        frame.vectors[0][1] = 0;
    } else {
        frame.generalPurpose[0] = static_cast<uint64_t>(value);
    }
}
template <typename Function>
struct FunctionTraits;

template <typename Return, typename... Args>
struct FunctionTraits<Return (*)(Args...)> {
    using ReturnType = Return;
    using ArgumentTuple = std::tuple<Args...>;
    static constexpr bool hasPointerArguments =
        (false || ... || std::is_pointer_v<std::remove_cv_t<Args>>);

    static exec::TranslatedBridgeABI abi() {
        return makeABI<Return, Args...>();
    }

    static core::Status invoke(Return (*function)(Args...),
                               exec::AArch64GuestServiceCallFrame& frame,
                               std::string_view symbol) {
        auto validation = validateWin32OpenGLGuestCall(
            symbol, frame, hasPointerArguments, legacyGuestPolicyState);
        if (!validation) return validation;
        ArgumentCursor cursor;
        ArgumentTuple arguments{};
        if (!readArguments(frame, cursor, arguments)) {
            return core::Status::error(
                core::StatusCode::InvalidArgument,
                "M8 OpenGL argument does not reference mapped guest memory");
        }
        if constexpr (std::is_void_v<Return>) {
            std::apply(function, arguments);
        } else {
            writeReturn(frame, std::apply(function, arguments));
        }
        return core::Status::ok();
    }
};
template <typename Function>
core::Status bindLegacy(std::string_view identity, std::string_view hostName,
                        exec::AArch64HostCallBridge& bridge,
                        uint64_t& guestAddress) {
    using Traits = FunctionTraits<Function>;
    const std::string ownedHostName(hostName);
    return bridge.bind(identity, Traits::abi(),
        [ownedHostName](exec::AArch64GuestServiceCallFrame& frame) -> core::Status {
            void* address = MOSAICOpenGLResolveCurrentSymbol(ownedHostName.c_str());
            if (address == nullptr) {
                return core::Status::error(
                    core::StatusCode::Unsupported,
                    "M8 OpenGL backend does not expose " + ownedHostName);
            }
            auto function = reinterpret_cast<Function>(address);
            return Traits::invoke(function, frame, ownedHostName);
        }, guestAddress);
}

std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}

}  // namespace

core::Status bindWin32OpenGLLegacySymbol(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress,
    bool& handled) {
    const std::string_view symbol = bareSymbol(symbolName);
#define MOSAIC_GL_LEGACY(name) \
    if (symbol == #name) { \
        handled = true; \
        return bindLegacy<decltype(&::name)>(symbolName, #name, bridge, guestAddress); \
    }
#include "Win32OpenGLLegacySymbols.inc"
#undef MOSAIC_GL_LEGACY

    handled = false;
    guestAddress = 0;
    return core::Status::ok();
}

}  // namespace mosaic::runtime::detail
#endif
