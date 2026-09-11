// Mosaic — CoreFoundation C runtime for translated Darwin guests on Win32.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32CoreFoundationRuntime.h"

#if defined(_WIN32)

#include <algorithm>
#include <array>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <mosaic/exec/AArch64HostCallBridge.h>

#include "Win32ProviderBridge.h"
#include "Win32ProviderMemory.h"

namespace mosaic::runtime::detail {
namespace {

constexpr size_t kArenaSize = 64U * 1024U;
constexpr uint64_t kStringTypeId = 0x4d5343460001ULL;
constexpr uint64_t kArrayTypeId = 0x4d5343460002ULL;
constexpr uint64_t kBooleanTypeId = 0x4d5343460003ULL;
enum class ObjectKind { String, Array, Boolean, Opaque };

struct Object {
    ObjectKind kind = ObjectKind::String;
    size_t retainCount = 1;
    bool immortal = false;
    std::string text;
    std::vector<uint64_t> values;
    bool booleanValue = false;
};

std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}

struct State {
    std::mutex mutex;
    alignas(16) std::array<uint8_t, kArenaSize> arena{};
    size_t offset = 0;
    std::unordered_map<uint64_t, Object> objects;
    std::unordered_map<std::string, uint64_t> dataSymbols;
    uint64_t currentApplication = 0;
    uint64_t currentApplicationSlot = 0;
    uint64_t englishLanguage = 0;

    State();
    uint64_t allocate(size_t size, size_t alignment = 8) {
        const size_t aligned = (offset + alignment - 1U) & ~(alignment - 1U);
        if (aligned > arena.size() || size > arena.size() - aligned) return 0;
        auto* pointer = arena.data() + aligned;
        std::memset(pointer, 0, size);
        offset = aligned + size;
        return reinterpret_cast<uint64_t>(pointer);
    }

    uint64_t createString(std::string text, bool immortal = false) {
        const uint64_t address = allocate(16, 8);
        if (address == 0) return 0;
        Object object;
        object.kind = ObjectKind::String;
        object.immortal = immortal;
        object.text = std::move(text);
        objects.emplace(address, std::move(object));
        return address;
    }

    uint64_t createArray(std::vector<uint64_t> values) {
        const uint64_t address = allocate(16, 8);
        if (address == 0) return 0;
        Object object;
        object.kind = ObjectKind::Array;
        object.values = std::move(values);
        objects.emplace(address, std::move(object));
        return address;
    }

    uint64_t createBoolean(bool value) {
        const uint64_t address = allocate(16, 8);
        if (address == 0) return 0;
        Object object;
        object.kind = ObjectKind::Boolean;
        object.immortal = true;
        object.booleanValue = value;
        objects.emplace(address, std::move(object));
        return address;
    }

    uint64_t createOpaque() {
        const uint64_t address = allocate(16, 8);
        if (address == 0) return 0;
        Object object;
        object.kind = ObjectKind::Opaque;
        object.immortal = true;
        objects.emplace(address, std::move(object));
        return address;
    }
};

State::State() {
    currentApplication = createString("kCFPreferencesCurrentApplication", true);
    englishLanguage = createString("en", true);
    currentApplicationSlot = allocate(sizeof(uint64_t), alignof(uint64_t));
    if (currentApplicationSlot != 0) {
        std::memcpy(reinterpret_cast<void*>(currentApplicationSlot),
                    &currentApplication, sizeof(currentApplication));
    }
}

State& state() {
    static State value;
    return value;
}

uint64_t pointerSlotLocked(State& value, uint64_t pointer) {
    const uint64_t slot = value.allocate(sizeof(uint64_t), alignof(uint64_t));
    if (slot != 0) std::memcpy(reinterpret_cast<void*>(slot), &pointer, sizeof(pointer));
    return slot;
}

uint64_t stringDataSymbolLocked(State& value, std::string_view symbol) {
    const uint64_t object = value.createString(std::string(symbol), true);
    return object == 0 ? 0 : pointerSlotLocked(value, object);
}

uint64_t resolveDataSymbolLocked(State& value, std::string_view symbol) {
    if (const auto found = value.dataSymbols.find(std::string(symbol));
        found != value.dataSymbols.end()) return found->second;

    uint64_t address = 0;
    if (symbol == "kCFAbsoluteTimeIntervalSince1970") {
        constexpr double interval = 978307200.0;
        address = value.allocate(sizeof(interval), alignof(double));
        if (address != 0) std::memcpy(reinterpret_cast<void*>(address), &interval, sizeof(interval));
    } else if (symbol == "kCFTypeArrayCallBacks" ||
               symbol == "kCFTypeDictionaryKeyCallBacks" ||
               symbol == "kCFTypeDictionaryValueCallBacks") {
        address = value.allocate(64, 8);
    } else if (symbol == "kCFAllocatorDefault" || symbol == "kCFAllocatorNull") {
        const uint64_t object = value.createOpaque();
        address = object == 0 ? 0 : pointerSlotLocked(value, object);
    } else if (symbol == "kCFBooleanFalse" || symbol == "kCFBooleanTrue") {
        const uint64_t object = value.createBoolean(symbol == "kCFBooleanTrue");
        address = object == 0 ? 0 : pointerSlotLocked(value, object);
    } else if (symbol == "NSCurrentLocaleDidChangeNotification" || symbol.starts_with("kCF")) {
        address = stringDataSymbolLocked(value, symbol);
    }
    if (address != 0) value.dataSymbols.emplace(std::string(symbol), address);
    return address;
}

bool readConstantString(const exec::AArch64GuestServiceCallFrame& frame,
                        uint64_t address, std::string& out) {
    const auto* header = readableGuestBytes(frame, address, 32);
    if (header == nullptr) return false;
    uint64_t bytesAddress = 0;
    int64_t length = 0;
    std::memcpy(&bytesAddress, header + 16, sizeof(bytesAddress));
    std::memcpy(&length, header + 24, sizeof(length));
    if (bytesAddress == 0 || length < 0 || length > (1 << 20)) return false;
    const auto* bytes = readableGuestBytes(
        frame, bytesAddress, static_cast<size_t>(length));
    if (bytes == nullptr) return false;
    out.assign(reinterpret_cast<const char*>(bytes), static_cast<size_t>(length));
    return true;
}

bool stringValue(const exec::AArch64GuestServiceCallFrame& frame,
                 uint64_t address, std::string& out) {
    {
        std::lock_guard lock(state().mutex);
        const auto found = state().objects.find(address);
        if (found != state().objects.end() && found->second.kind == ObjectKind::String) {
            out = found->second.text;
            return true;
        }
    }
    return readConstantString(frame, address, out);
}

uint64_t typeIdFor(const exec::AArch64GuestServiceCallFrame& frame,
                   uint64_t address) {
    {
        std::lock_guard lock(state().mutex);
        const auto found = state().objects.find(address);
        if (found != state().objects.end()) {
            if (found->second.kind == ObjectKind::String) return kStringTypeId;
            if (found->second.kind == ObjectKind::Array) return kArrayTypeId;
            if (found->second.kind == ObjectKind::Boolean) return kBooleanTypeId;
            return 0;
        }
    }
    std::string ignored;
    return readConstantString(frame, address, ignored) ? kStringTypeId : 0;
}

core::Status bindCall(std::string_view symbolName,
                      exec::AArch64HostCallBridge& bridge,
                      uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(symbolName));
    return bindWin32ProviderCall("CoreFoundation", symbolName, bridge,
        [symbol](auto& frame) -> core::Status {
            if (symbol == "CFStringGetTypeID") {
                frame.generalPurpose[0] = kStringTypeId;
                return core::Status::ok();
            }
            if (symbol == "CFArrayGetTypeID") {
                frame.generalPurpose[0] = kArrayTypeId;
                return core::Status::ok();
            }
            if (symbol == "CFBooleanGetTypeID") {
                frame.generalPurpose[0] = kBooleanTypeId;
                return core::Status::ok();
            }
            if (symbol == "CFBooleanGetValue") {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[0]);
                frame.generalPurpose[0] = found != state().objects.end() &&
                    found->second.kind == ObjectKind::Boolean && found->second.booleanValue ? 1 : 0;
                return core::Status::ok();
            }
            if (symbol == "CFGetTypeID") {
                frame.generalPurpose[0] = typeIdFor(frame, frame.generalPurpose[0]);
                return core::Status::ok();
            }
            if (symbol == "CFLocaleCopyPreferredLanguages") {
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] = state().createArray({state().englishLanguage});
                return core::Status::ok();
            }
            if (symbol == "CFPreferencesCopyAppValue") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "CFArrayGetCount") {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[0]);
                frame.generalPurpose[0] = found != state().objects.end() &&
                    found->second.kind == ObjectKind::Array
                    ? found->second.values.size() : 0;
                return core::Status::ok();
            }
            if (symbol == "CFArrayGetValueAtIndex") {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[0]);
                const size_t index = static_cast<size_t>(frame.generalPurpose[1]);
                frame.generalPurpose[0] = found != state().objects.end() &&
                    found->second.kind == ObjectKind::Array && index < found->second.values.size()
                    ? found->second.values[index] : 0;
                return core::Status::ok();
            }
            if (symbol == "CFStringGetCString") {
                std::string value;
                if (!stringValue(frame, frame.generalPurpose[0], value)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const size_t capacity = static_cast<size_t>(frame.generalPurpose[2]);
                if (frame.generalPurpose[1] == 0 || capacity == 0 || value.size() + 1U > capacity) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                auto* destination = writableGuestBytes(
                    frame, frame.generalPurpose[1], capacity);
                if (destination == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "CFStringGetCString destination is unmapped");
                }
                std::memcpy(destination, value.c_str(), value.size() + 1U);
                frame.generalPurpose[0] = 1;
                return core::Status::ok();
            }
            if (symbol == "CFRetain") {
                const uint64_t objectAddress = frame.generalPurpose[0];
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(objectAddress);
                if (found != state().objects.end() && !found->second.immortal)
                    ++found->second.retainCount;
                frame.generalPurpose[0] = objectAddress;
                return core::Status::ok();
            }
            if (symbol == "CFRelease") {
                const uint64_t objectAddress = frame.generalPurpose[0];
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(objectAddress);
                if (found != state().objects.end() && !found->second.immortal) {
                    if (found->second.retainCount > 1) --found->second.retainCount;
                    else state().objects.erase(found);
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            return core::Status::error(core::StatusCode::Unsupported,
                                       "unsupported translated CoreFoundation call: " + symbol);
        }, guestAddress);
}

}  // namespace
uint64_t win32CoreFoundationCreateString(std::string_view text, bool immortal) {
    std::lock_guard lock(state().mutex);
    return state().createString(std::string(text), immortal);
}
bool win32CoreFoundationStringValue(
    const exec::AArch64GuestServiceCallFrame& frame,
    uint64_t address, std::string& out) {
    return stringValue(frame, address, out);
}
Win32CoreFoundationRuntimeData win32CoreFoundationRuntimeData() noexcept {
    auto& value = state();
    return {reinterpret_cast<uint64_t>(value.arena.data()), value.arena.size()};
}

core::Status resolveWin32CoreFoundationDataSymbol(
    std::string_view symbolName, uint64_t& guestAddress, bool& handled) {
    handled = true;
    const auto symbol = bareSymbol(symbolName);
    if (symbol == "kCFPreferencesCurrentApplication") {
        guestAddress = state().currentApplicationSlot;
        return core::Status::ok();
    }
    {
        std::lock_guard lock(state().mutex);
        guestAddress = resolveDataSymbolLocked(state(), symbol);
    }
    handled = guestAddress != 0;
    return core::Status::ok();
}

core::Status bindWin32CoreFoundationSymbol(
    std::string_view symbolName, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress, bool& handled) {
    const auto symbol = bareSymbol(symbolName);
    const bool supported = symbol == "CFArrayGetCount" ||
        symbol == "CFArrayGetValueAtIndex" || symbol == "CFArrayGetTypeID" ||
        symbol == "CFBooleanGetTypeID" || symbol == "CFBooleanGetValue" ||
        symbol == "CFGetTypeID" || symbol == "CFLocaleCopyPreferredLanguages";
    const bool supportedTail = symbol == "CFPreferencesCopyAppValue" ||
        symbol == "CFRelease" || symbol == "CFRetain" ||
        symbol == "CFStringGetCString" || symbol == "CFStringGetTypeID";
    if (!supported && !supportedTail) {
        handled = false;
        guestAddress = 0;
        return core::Status::ok();
    }
    handled = true;
    return bindCall(symbolName, bridge, guestAddress);
}

}  // namespace mosaic::runtime::detail

#endif
