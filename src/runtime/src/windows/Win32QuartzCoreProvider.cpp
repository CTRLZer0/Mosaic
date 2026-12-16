// Mosaic - Win32 QuartzCore provider for translated Darwin guests.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32QuartzCoreProvider.h"

#if defined(_WIN32)
#include <array>
#include <chrono>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/objc/RuntimeBridge.h>
#include <mosaic/objc/WindowsHostRuntime.h>

#include "Win32CoreFoundationRuntime.h"
#include "Win32ProviderBridge.h"
#include "Win32ProviderMemory.h"

namespace mosaic::runtime::detail {
namespace {

constexpr size_t kArenaSize = 32U * 1024U;

struct State {
    std::mutex mutex;
    alignas(16) std::array<uint8_t, kArenaSize> arena{};
    size_t offset = 0;
    std::unordered_map<std::string, uint64_t> dataSlots;

    uint64_t allocate(size_t size, size_t alignment = 8) {
        const size_t aligned = (offset + alignment - 1U) & ~(alignment - 1U);
        if (aligned > arena.size() || size > arena.size() - aligned) return 0;
        auto* pointer = arena.data() + aligned;
        std::memset(pointer, 0, size);
        offset = aligned + size;
        return reinterpret_cast<uint64_t>(pointer);
    }

    uint64_t stringConstantSlot(std::string_view key,
                                std::string_view value) {
        const std::string mapKey(key);
        if (const auto found = dataSlots.find(mapKey); found != dataSlots.end()) {
            return found->second;
        }
        const uint64_t object = win32CoreFoundationCreateString(value, true);
        const uint64_t slot = allocate(8, 8);
        if (slot == 0) return 0;
        std::memcpy(reinterpret_cast<void*>(slot), &object, sizeof(object));
        dataSlots.emplace(mapKey, slot);
        return slot;
    }
};

State& state() {
    static State value;
    return value;
}

std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}

core::Status ensureQuartzCoreClasses() {
    struct ClassSpec {
        const char* name;
        const char* superclass;
    };
    static constexpr ClassSpec kClasses[] = {
        {"NSObject", ""},
        {"CALayer", "NSObject"},
        {"CAMetalLayer", "CALayer"},
        {"CAShapeLayer", "CALayer"},
        {"CAGradientLayer", "CALayer"},
        {"CATextLayer", "CALayer"},
        {"CAAnimation", "NSObject"},
        {"CABasicAnimation", "CAAnimation"},
        {"CAAnimationGroup", "CAAnimation"},
        {"CASpringAnimation", "CAAnimation"},
        {"CATransition", "CAAnimation"},
        {"CADisplay", "NSObject"},
        {"CAFilter", "NSObject"},
        {"CAMediaTimingFunction", "NSObject"},
        {"CARenderer", "NSObject"},
        {"CATransaction", "NSObject"},
    };
    for (const auto& spec : kClasses) {
        if (objc::nativeClass(spec.name) != nullptr) continue;
        void* cls = nullptr;
        auto status = objc::ensureWindowsHostClass(
            spec.name, spec.superclass, cls);
        if (!status) return status;
    }
    return core::Status::ok();
}

const char* quartzCoreConstantValue(std::string_view symbol) {
    if (symbol == "kCAAlignmentCenter") return "center";
    if (symbol == "kCACornerCurveContinuous") return "continuous";
    if (symbol == "kCAFilterInputColorMatrix") return "inputColorMatrix";
    if (symbol == "kCAFilterVibrantColorMatrix") return "vibrantColorMatrix";
    if (symbol == "kCALineCapRound") return "round";
    if (symbol == "kCAMediaTimingFunctionDefault") return "default";
    if (symbol == "kCAMediaTimingFunctionEaseIn") return "easeIn";
    if (symbol == "kCAMediaTimingFunctionEaseOut") return "easeOut";
    if (symbol == "kCAMediaTimingFunctionEaseInEaseOut") return "easeInEaseOut";
    if (symbol == "kCARendererColorSpace") return "colorSpace";
    if (symbol == "kCATransitionPush") return "push";
    if (symbol == "kCATransitionFromLeft") return "fromLeft";
    if (symbol == "kCATransitionFromRight") return "fromRight";
    if (symbol == "kCATransitionFromTop") return "fromTop";
    return nullptr;
}

double readVectorDouble(const exec::AArch64GuestServiceCallFrame& frame,
                        size_t index) {
    double value = 0.0;
    std::memcpy(&value, &frame.vectors[index][0], sizeof(value));
    return value;
}

void writeVectorDouble(exec::AArch64GuestServiceCallFrame& frame,
                       double value) {
    std::memcpy(&frame.vectors[0][0], &value, sizeof(value));
    frame.vectors[0][1] = 0;
}

}  // namespace
bool isWin32QuartzCoreInstallName(std::string_view installName) noexcept {
    const auto slash = installName.find_last_of("/\\");
    const auto base = slash == std::string_view::npos
        ? installName : installName.substr(slash + 1);
    return base == "QuartzCore";
}

Win32QuartzCoreRuntimeData win32QuartzCoreRuntimeData() noexcept {
    auto& value = state();
    return {reinterpret_cast<uint64_t>(value.arena.data()), value.arena.size()};
}

core::Status resolveWin32QuartzCoreProviderSymbol(
    std::string_view symbolName,
    uint64_t& guestAddress,
    bool& handled) {
    guestAddress = 0;
    handled = true;
    auto status = ensureQuartzCoreClasses();
    if (!status) return status;

    const auto symbol = bareSymbol(symbolName);
    constexpr std::string_view kClassPrefix = "OBJC_CLASS_$_";
    constexpr std::string_view kMetaClassPrefix = "OBJC_METACLASS_$_";
    if (symbol.starts_with(kClassPrefix) ||
        symbol.starts_with(kMetaClassPrefix)) {
        const bool metaclass = symbol.starts_with(kMetaClassPrefix);
        const std::string className(symbol.substr(
            (metaclass ? kMetaClassPrefix : kClassPrefix).size()));
        void* cls = metaclass ? objc::nativeMetaClass(className)
                              : objc::nativeClass(className);
        if (cls == nullptr) {
            handled = false;
            return core::Status::ok();
        }
        guestAddress = reinterpret_cast<uint64_t>(cls);
        return core::Status::ok();
    }
    if (const char* value = quartzCoreConstantValue(symbol);
        value != nullptr) {
        std::lock_guard lock(state().mutex);
        guestAddress = state().stringConstantSlot(symbol, value);
        if (guestAddress == 0) {
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "QuartzCore data arena is full");
        }
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status bindWin32QuartzCoreProviderSymbol(
    std::string_view symbolName, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress, bool& handled) {
    auto status = resolveWin32QuartzCoreProviderSymbol(
        symbolName, guestAddress, handled);
    if (!status || handled) return status;

    const auto symbol = bareSymbol(symbolName);
    if (symbol == "CACurrentMediaTime") {
        handled = true;
        return bindWin32ProviderCall("QuartzCore", symbolName, bridge,
            [](auto& frame) {
                const double seconds = std::chrono::duration<double>(
                    std::chrono::steady_clock::now().time_since_epoch()).count();
                writeVectorDouble(frame, seconds);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "CARenderServerGetDebugOption" ||
        symbol == "CARenderServerGetFrameCounter" ||
        symbol == "CARenderServerSetDebugOption") {
        handled = true;
        return bindWin32ProviderCall("QuartzCore", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "CACornerRadiiEqualToRadii") {
        handled = true;
        return bindWin32ProviderCall("QuartzCore", symbolName, bridge,
            [](auto& frame) -> core::Status {
                const auto* left = readableGuestBytes(
                    frame, frame.generalPurpose[0], 64);
                const auto* right = readableGuestBytes(
                    frame, frame.generalPurpose[1], 64);
                if (left == nullptr || right == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "CACornerRadii arguments are unmapped");
                }
                bool equal = true;
                for (size_t index = 0; index < 8; ++index) {
                    double a = 0.0;
                    double b = 0.0;
                    std::memcpy(&a, left + index * sizeof(double), sizeof(a));
                    std::memcpy(&b, right + index * sizeof(double), sizeof(b));
                    if (!(a == b)) {
                        equal = false;
                        break;
                    }
                }
                frame.generalPurpose[0] = equal ? 1U : 0U;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "CAFrameRateRangeIsEqualToRange") {
        handled = true;
        return bindWin32ProviderCall("QuartzCore", symbolName, bridge,
            [](auto& frame) -> core::Status {
                float values[6]{};
                for (size_t index = 0; index < 6; ++index) {
                    std::memcpy(&values[index], &frame.vectors[index][0],
                                sizeof(float));
                }
                const bool equal = values[0] == values[3] &&
                                   values[1] == values[4] &&
                                   values[2] == values[5];
                frame.generalPurpose[0] = equal ? 1U : 0U;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "CATransform3DScale") {
        handled = true;
        return bindWin32ProviderCall("QuartzCore", symbolName, bridge,
            [](auto& frame) {
                const uint64_t transform = frame.generalPurpose[0];
                const uint64_t destination = frame.indirectResult;
                if (destination == 0) {
                    return core::Status::error(core::StatusCode::InvalidArgument,
                                               "CATransform3DScale indirect result is null");
                }
                const auto* input = readableGuestBytes(frame, transform, 128);
                auto* output = writableGuestBytes(frame, destination, 128);
                if (input == nullptr || output == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "CATransform3DScale transform is unmapped");
                }
                std::memcpy(output, input, 128);
                double sx = 0.0, sy = 0.0, sz = 0.0;
                std::memcpy(&sx, &frame.vectors[0][0], sizeof(sx));
                std::memcpy(&sy, &frame.vectors[1][0], sizeof(sy));
                std::memcpy(&sz, &frame.vectors[2][0], sizeof(sz));
                double transformed[16] = {};
                std::memcpy(transformed, input, sizeof(transformed));
                transformed[0] *= sx;   // m11
                transformed[5] *= sy;   // m22
                transformed[10] *= sz;  // m33
                std::memcpy(output, transformed, sizeof(transformed));
                frame.generalPurpose[0] = destination;
                return core::Status::ok();
            }, guestAddress);
    }
    handled = false;
    return core::Status::ok();
}

}  // namespace mosaic::runtime::detail
#endif
