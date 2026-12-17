// Mosaic — CoreFoundation C runtime for translated Darwin guests on Win32.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32CoreFoundationRuntime.h"

#if defined(_WIN32)

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/objc/WindowsHostRuntime.h>

#include "Win32FoundationRuntime.h"
#include "Win32ProviderBridge.h"
#include "Win32ProviderMemory.h"

namespace mosaic::runtime::detail {
namespace {

std::string normalizeCoreFoundationPath(std::string path) {
    std::replace(path.begin(), path.end(), '\\', '/');
    if (path.size() >= 3 &&
        ((path[0] >= 'A' && path[0] <= 'Z') ||
         (path[0] >= 'a' && path[0] <= 'z')) &&
        path[1] == ':' && path[2] == '/') {
        path.insert(path.begin(), '/');
    }
    return path;
}

constexpr size_t kArenaSize = 64U * 1024U;
constexpr uint64_t kStringTypeId = 0x4d5343460001ULL;
constexpr uint64_t kArrayTypeId = 0x4d5343460002ULL;
constexpr uint64_t kBooleanTypeId = 0x4d5343460003ULL;
constexpr uint64_t kDictionaryTypeId = 0x4d5343460004ULL;
constexpr uint64_t kNumberTypeId = 0x4d5343460005ULL;
constexpr uint64_t kErrorTypeId = 0x4d5343460006ULL;
constexpr uint64_t kDateTypeId = 0x4d5343460007ULL;
constexpr uint64_t kSetTypeId = 0x4d5343460008ULL;
constexpr uint64_t kDataTypeId = 0x4d5343460009ULL;
constexpr uint64_t kLocaleTypeId = 0x4d534346000aULL;
constexpr uint64_t kRunLoopTypeId = 0x4d534346000bULL;
constexpr uint64_t kRunLoopSourceTypeId = 0x4d534346000cULL;
constexpr uint64_t kRunLoopObserverTypeId = 0x4d534346000dULL;
constexpr uint64_t kUUIDTypeId = 0x4d534346000eULL;
constexpr uint64_t kCharacterSetTypeId = 0x4d534346000fULL;
constexpr uint64_t kStringTokenizerTypeId = 0x4d5343460010ULL;

enum class ObjectKind {
    String, Array, Boolean, Dictionary, Number, URL, Bundle, Error, Opaque,
    Date, Set, Data, Locale, RunLoop, RunLoopSource, RunLoopObserver, UUID,
    CharacterSet, StringTokenizer,
};

struct Object {
    ObjectKind kind = ObjectKind::String;
    size_t retainCount = 1;
    bool immortal = false;
    std::string text;
    std::vector<uint64_t> values;
    std::vector<std::pair<uint64_t, uint64_t>> entries;
    bool booleanValue = false;
    int64_t numberValue = 0;
    uint64_t domainObject = 0;
    uint64_t userInfoObject = 0;
    double doubleValue = 0.0;
    bool numberIsFloat = false;
    int numberType = 0;
    std::vector<uint8_t> bytes;
    uint64_t byteBuffer = 0;
    size_t byteCapacity = 0;
    uint64_t cStringBuffer = 0;
    uint64_t utf16Buffer = 0;
    uint64_t utf16Length = 0;
    uint64_t callbackBlock = 0;
    uint64_t callbackFunction = 0;
    uint64_t contextAddress = 0;
    uint64_t activityMask = 0;
    bool flagValue = false;
    bool repeats = false;
    bool invalidated = false;
    bool signaled = false;
    std::vector<uint64_t> pendingBlocks;
    std::vector<uint64_t> sources;
    std::vector<uint64_t> observers;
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
    std::unordered_map<std::string, uint64_t> objectSymbols;
    uint64_t currentApplication = 0;
    uint64_t currentApplicationSlot = 0;
    uint64_t englishLanguage = 0;
    uint64_t mainBundle = 0;
    uint64_t bundleIdentifier = 0;
    std::string bundlePath;
    std::string executablePath;
    uint64_t defaultAllocator = 0;
    uint64_t mainRunLoop = 0;
    bool runLoopStopRequested = false;
    std::unordered_map<std::string, uint64_t> preferences;
    std::array<uint64_t, 32> predefinedCharacterSets{};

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
        // CFBoolean is toll-free bridged to NSNumber. Use a Foundation
        // NSNumber host object so Objective-C message sends such as
        // -boolValue work, while keeping the CoreFoundation object table
        // entry for CFBooleanGetValue/CFGetTypeID/CFRetain/CFRelease.
        const uint64_t address =
            win32FoundationCreateNumberObject(value ? "1" : "0");
        if (address == 0) return 0;
        Object object;
        object.kind = ObjectKind::Boolean;
        object.immortal = true;
        object.booleanValue = value;
        objects.emplace(address, std::move(object));
        return address;
    }

    uint64_t createNumber(int64_t value) {
        const uint64_t address =
            win32FoundationCreateNumberObject(std::to_string(value));
        if (address == 0) return 0;
        Object object;
        object.kind = ObjectKind::Number;
        object.numberValue = value;
        objects.emplace(address, std::move(object));
        return address;
    }

    uint64_t createDictionary(std::vector<std::pair<uint64_t, uint64_t>> entries = {}) {
        const uint64_t address = allocate(16, 8);
        if (address == 0) return 0;
        Object object;
        object.kind = ObjectKind::Dictionary;
        object.entries = std::move(entries);
        objects.emplace(address, std::move(object));
        return address;
    }

    uint64_t createURL(std::string path, bool immortal = false) {
        const uint64_t address = allocate(16, 8);
        if (address == 0) return 0;
        Object object;
        object.kind = ObjectKind::URL;
        object.immortal = immortal;
        object.text = normalizeCoreFoundationPath(std::move(path));
        objects.emplace(address, std::move(object));
        return address;
    }

    uint64_t createBundle(std::string path, bool immortal = false) {
        const uint64_t address = allocate(16, 8);
        if (address == 0) return 0;
        Object object;
        object.kind = ObjectKind::Bundle;
        object.immortal = immortal;
        object.text = normalizeCoreFoundationPath(std::move(path));
        objects.emplace(address, std::move(object));
        return address;
    }

    uint64_t createError(uint64_t domain, int64_t code, uint64_t userInfo) {
        const uint64_t address = allocate(16, 8);
        if (address == 0) return 0;
        Object object;
        object.kind = ObjectKind::Error;
        object.domainObject = domain;
        object.numberValue = code;
        object.userInfoObject = userInfo;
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

    uint64_t createEmpty(ObjectKind kind, bool immortal = false) {
        const uint64_t address = allocate(16, 8);
        if (address == 0) return 0;
        Object object;
        object.kind = kind;
        object.immortal = immortal;
        objects.emplace(address, std::move(object));
        return address;
    }

    uint64_t ensureDefaultAllocator() {
        if (defaultAllocator == 0) defaultAllocator = createOpaque();
        return defaultAllocator;
    }

    uint64_t ensureRunLoop() {
        if (mainRunLoop == 0) {
            mainRunLoop = createEmpty(ObjectKind::RunLoop, true);
        }
        return mainRunLoop;
    }

    uint64_t createSet() {
        return createEmpty(ObjectKind::Set);
    }

    uint64_t createData(std::vector<uint8_t> data) {
        const uint64_t address = allocate(16, 8);
        if (address == 0) return 0;
        Object object;
        object.kind = ObjectKind::Data;
        object.bytes = std::move(data);
        objects.emplace(address, std::move(object));
        return address;
    }

    uint64_t createDate(double at) {
        const uint64_t address = allocate(16, 8);
        if (address == 0) return 0;
        Object object;
        object.kind = ObjectKind::Date;
        object.doubleValue = at;
        objects.emplace(address, std::move(object));
        return address;
    }

    uint64_t createLocale(std::string identifier) {
        const uint64_t address = allocate(16, 8);
        if (address == 0) return 0;
        Object object;
        object.kind = ObjectKind::Locale;
        object.text = std::move(identifier);
        objects.emplace(address, std::move(object));
        return address;
    }

    uint64_t createUUID(std::vector<uint8_t> data) {
        const uint64_t address = allocate(16, 8);
        if (address == 0) return 0;
        Object object;
        object.kind = ObjectKind::UUID;
        object.bytes = std::move(data);
        objects.emplace(address, std::move(object));
        return address;
    }

    uint64_t createCharacterSet(int64_t predefined, bool immortal = false) {
        const uint64_t address = allocate(16, 8);
        if (address == 0) return 0;
        Object object;
        object.kind = ObjectKind::CharacterSet;
        object.immortal = immortal;
        object.numberValue = predefined;
        objects.emplace(address, std::move(object));
        return address;
    }

    uint64_t createStringTokenizer(std::string source) {
        const uint64_t address = allocate(16, 8);
        if (address == 0) return 0;
        Object object;
        object.kind = ObjectKind::StringTokenizer;
        object.text = std::move(source);
        object.numberValue = -1;
        objects.emplace(address, std::move(object));
        return address;
    }

    uint64_t createRunLoopSource(uint64_t context, int64_t order) {
        const uint64_t address = allocate(16, 8);
        if (address == 0) return 0;
        Object object;
        object.kind = ObjectKind::RunLoopSource;
        object.contextAddress = context;
        object.numberValue = order;
        objects.emplace(address, std::move(object));
        return address;
    }

    uint64_t createRunLoopObserver(uint64_t activities, bool repeatsFlag,
                                   int64_t order, uint64_t block,
                                   uint64_t callout, uint64_t context) {
        const uint64_t address = allocate(16, 8);
        if (address == 0) return 0;
        Object object;
        object.kind = ObjectKind::RunLoopObserver;
        object.activityMask = activities;
        object.repeats = repeatsFlag;
        object.numberValue = order;
        object.callbackBlock = block;
        object.callbackFunction = callout;
        object.contextAddress = context;
        objects.emplace(address, std::move(object));
        return address;
    }

    uint64_t createNumberTyped(int64_t value, double doubleVal, bool isFloat,
                               int type) {
        char text[64];
        if (isFloat) {
            std::snprintf(text, sizeof(text), "%.17g", doubleVal);
        } else {
            std::snprintf(text, sizeof(text), "%lld",
                          static_cast<long long>(value));
        }
        const uint64_t address = win32FoundationCreateNumberObject(text);
        if (address == 0) return 0;
        Object object;
        object.kind = ObjectKind::Number;
        object.numberValue = value;
        object.doubleValue = doubleVal;
        object.numberIsFloat = isFloat;
        object.numberType = type;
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

uint64_t stringDataSymbolValueLocked(State& value, std::string_view text) {
    const uint64_t object = value.createString(std::string(text), true);
    return object == 0 ? 0 : pointerSlotLocked(value, object);
}

uint64_t resolveDataSymbolLocked(State& value, std::string_view symbol) {
    if (const auto found = value.dataSymbols.find(std::string(symbol));
        found != value.dataSymbols.end()) return found->second;

    uint64_t address = 0;
    if (symbol == "__CFOASafe" || symbol == "_CFMZEnabled") {
        address = value.allocate(8, 8);
    } else if (symbol == "__CFGenericTypeID") {
        address = value.allocate(8, 8);
        if (address != 0) {
            const uint64_t typeId = 0x4d53434600ffULL;
            std::memcpy(reinterpret_cast<void*>(address), &typeId, sizeof(typeId));
        }
    } else if (symbol == "NSCalendarDayChangedNotification" ||
               symbol == "NSGenericException" ||
               symbol == "NSInternalInconsistencyException" ||
               symbol == "NSInvalidArgumentException" ||
               symbol == "NSRangeException" ||
               symbol == "NSURLCustomIconKey" ||
               symbol == "NSURLEffectiveIconKey" ||
               symbol == "NSURLLabelColorKey" ||
               symbol == "NSURLContentTypeKey" ||
               symbol == "NSURLQuarantinePropertiesKey" ||
               symbol == "NSURLVolumeAvailableCapacityForImportantUsageKey" ||
               symbol == "NSURLVolumeIsRootFileSystemKey") {
        address = stringDataSymbolValueLocked(value, symbol);
    } else if (symbol == "NSStringTransformStripDiacritics") {
        address = stringDataSymbolValueLocked(
            value, "NFD; [:Nonspacing Mark:] Remove; NFC");
    } else if (symbol == "_kCFSystemVersionProductNameKey") {
        address = stringDataSymbolValueLocked(value, "ProductName");
    } else if (symbol == "_kCFSystemVersionProductVersionKey") {
        address = stringDataSymbolValueLocked(value, "ProductVersion");
    } else if (symbol == "_kCFSystemVersionBuildVersionKey") {
        address = stringDataSymbolValueLocked(value, "ProductBuildVersion");
    } else if (symbol == "__NSArray0__struct") {
        const auto existing = value.objectSymbols.find(std::string(symbol));
        if (existing != value.objectSymbols.end()) return existing->second;
        const uint64_t object = win32FoundationEmptyArray();
        if (object != 0) value.objectSymbols.emplace(std::string(symbol), object);
        return object;
    }
    if (symbol == "__NSDictionary0__struct") {
        const auto existing = value.objectSymbols.find(std::string(symbol));
        if (existing != value.objectSymbols.end()) return existing->second;
        const uint64_t object = win32FoundationEmptyDictionary();
        if (object != 0) value.objectSymbols.emplace(std::string(symbol), object);
        return object;
    }
    if (symbol == "_kCFBundleShortVersionStringKey") {
        address = stringDataSymbolLocked(value, "CFBundleShortVersionString");
    } else if (symbol == "NSDefaultRunLoopMode") {
        address = stringDataSymbolLocked(value, "kCFRunLoopDefaultMode");
    } else if (symbol == "NSRunLoopCommonModes") {
        address = stringDataSymbolLocked(value, "kCFRunLoopCommonModes");
    } else if (symbol == "NSModalPanelRunLoopMode") {
        address = stringDataSymbolLocked(value, "kCFRunLoopModalPanelMode");
    } else if (symbol == "NSImageNameApplicationIcon") {
        address = stringDataSymbolLocked(value, "NSApplicationIcon");
    } else if (symbol == "kCFAbsoluteTimeIntervalSince1970") {
        constexpr double interval = 978307200.0;
        address = value.allocate(sizeof(interval), alignof(double));
        if (address != 0) std::memcpy(reinterpret_cast<void*>(address), &interval, sizeof(interval));
    } else if (symbol == "kCFTypeArrayCallBacks" ||
               symbol == "kCFTypeDictionaryKeyCallBacks" ||
               symbol == "kCFTypeDictionaryValueCallBacks") {
        address = value.allocate(64, 8);
    } else if (symbol == "kCFAllocatorDefault" || symbol == "kCFAllocatorNull") {
        const uint64_t object = symbol == "kCFAllocatorDefault"
            ? value.ensureDefaultAllocator() : value.createOpaque();
        address = object == 0 ? 0 : pointerSlotLocked(value, object);
    } else if (symbol == "__kCFBooleanFalse" || symbol == "__kCFBooleanTrue") {
        // The double-underscore symbol resolves directly to the CFBoolean
        // object; Mach-O references bind the GOT slot to that object address.
        const bool flag = symbol == "__kCFBooleanTrue";
        address = value.createBoolean(flag);
    } else if (symbol == "kCFBooleanFalse" || symbol == "kCFBooleanTrue") {
        // The public single-underscore symbol is a pointer variable holding
        // the CFBoolean object address.
        const bool flag = symbol == "kCFBooleanTrue";
        const uint64_t object = value.createBoolean(flag);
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

bool objectText(uint64_t address, ObjectKind kind, std::string& out) {
    std::lock_guard lock(state().mutex);
    const auto found = state().objects.find(address);
    if (found == state().objects.end() || found->second.kind != kind) return false;
    out = found->second.text;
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
    if (win32FoundationStringValue(frame, address, out)) return true;
    return readConstantString(frame, address, out);
}

uint64_t typeIdFor(const exec::AArch64GuestServiceCallFrame& frame,
                   uint64_t address) {
    {
        std::lock_guard lock(state().mutex);
        const auto found = state().objects.find(address);
        if (found != state().objects.end()) {
            switch (found->second.kind) {
                case ObjectKind::String: return kStringTypeId;
                case ObjectKind::Array: return kArrayTypeId;
                case ObjectKind::Boolean: return kBooleanTypeId;
                case ObjectKind::Dictionary: return kDictionaryTypeId;
                case ObjectKind::Number: return kNumberTypeId;
                case ObjectKind::Error: return kErrorTypeId;
                case ObjectKind::Date: return kDateTypeId;
                case ObjectKind::Set: return kSetTypeId;
                case ObjectKind::Data: return kDataTypeId;
                case ObjectKind::Locale: return kLocaleTypeId;
                case ObjectKind::RunLoop: return kRunLoopTypeId;
                case ObjectKind::RunLoopSource: return kRunLoopSourceTypeId;
                case ObjectKind::RunLoopObserver: return kRunLoopObserverTypeId;
                case ObjectKind::UUID: return kUUIDTypeId;
                case ObjectKind::CharacterSet: return kCharacterSetTypeId;
                case ObjectKind::StringTokenizer: return kStringTokenizerTypeId;
                default: return 0;
            }
        }
    }
    uint64_t isa = 0;
    bool readIsa = false;
    if (const auto* bytes = readableGuestBytes(frame, address, sizeof(isa));
        bytes != nullptr) {
        std::memcpy(&isa, bytes, sizeof(isa));
        readIsa = true;
    } else if (mosaic::exec::isHostReadableRange(address, sizeof(isa))) {
        std::memcpy(&isa, reinterpret_cast<const void*>(address), sizeof(isa));
        readIsa = true;
    }
    if (readIsa && isa != 0) {
        std::string className;
        if (objc::windowsRuntimeClassName(isa, className)) {
            if (className.find("NSError") != std::string::npos ||
                className.find("SwiftNativeNSError") != std::string::npos) {
                return kErrorTypeId;
            }
        }
    }
    switch (win32FoundationObjectCategory(address)) {
        case Win32FoundationObjectCategory::String: return kStringTypeId;
        case Win32FoundationObjectCategory::Array: return kArrayTypeId;
        case Win32FoundationObjectCategory::Dictionary:
            return kDictionaryTypeId;
        default: break;
    }
    std::string ignored;
    if (win32FoundationStringValue(frame, address, ignored)) return kStringTypeId;
    return readConstantString(frame, address, ignored) ? kStringTypeId : 0;
}

bool objectValuesEqualLocked(const State& value, uint64_t lhs, uint64_t rhs) {
    if (lhs == rhs) return true;
    const auto left = value.objects.find(lhs);
    const auto right = value.objects.find(rhs);
    if (left == value.objects.end() || right == value.objects.end()) return false;
    const Object& a = left->second;
    const Object& b = right->second;
    if (a.kind != b.kind) return false;
    switch (a.kind) {
        case ObjectKind::String:
        case ObjectKind::URL:
        case ObjectKind::Bundle:
        case ObjectKind::Locale:
            return a.text == b.text;
        case ObjectKind::Array:
        case ObjectKind::Set: {
            if (a.values.size() != b.values.size()) return false;
            for (size_t index = 0; index < a.values.size(); ++index) {
                if (!objectValuesEqualLocked(value, a.values[index], b.values[index])) {
                    return false;
                }
            }
            return true;
        }
        case ObjectKind::Dictionary: {
            if (a.entries.size() != b.entries.size()) return false;
            for (const auto& entry : a.entries) {
                bool matched = false;
                for (const auto& other : b.entries) {
                    if (objectValuesEqualLocked(value, entry.first, other.first)) {
                        if (!objectValuesEqualLocked(value, entry.second, other.second)) {
                            return false;
                        }
                        matched = true;
                        break;
                    }
                }
                if (!matched) return false;
            }
            return true;
        }
        case ObjectKind::Boolean:
            return a.booleanValue == b.booleanValue;
        case ObjectKind::Number:
            if (a.numberIsFloat || b.numberIsFloat) {
                const double lhsValue = a.numberIsFloat
                    ? a.doubleValue : static_cast<double>(a.numberValue);
                const double rhsValue = b.numberIsFloat
                    ? b.doubleValue : static_cast<double>(b.numberValue);
                return lhsValue == rhsValue;
            }
            return a.numberValue == b.numberValue;
        case ObjectKind::Data:
        case ObjectKind::UUID:
            return a.bytes == b.bytes;
        case ObjectKind::Date:
            return a.doubleValue == b.doubleValue;
        case ObjectKind::Error:
            return a.domainObject == b.domainObject &&
                   a.numberValue == b.numberValue &&
                   a.userInfoObject == b.userInfoObject;
        case ObjectKind::CharacterSet:
            return a.numberValue == b.numberValue;
        default:
            return false;
    }
}

bool dictionaryKeysEqualLocked(const State& value, uint64_t lhs, uint64_t rhs) {
    return objectValuesEqualLocked(value, lhs, rhs);
}

std::u16string utf16FromUtf8(std::string_view input) {
    std::u16string out;
    out.reserve(input.size());
    size_t index = 0;
    while (index < input.size()) {
        const unsigned char lead = static_cast<unsigned char>(input[index]);
        uint32_t codePoint = 0;
        size_t extra = 0;
        if (lead < 0x80) {
            codePoint = lead;
        } else if ((lead & 0xE0) == 0xC0) {
            codePoint = lead & 0x1F;
            extra = 1;
        } else if ((lead & 0xF0) == 0xE0) {
            codePoint = lead & 0x0F;
            extra = 2;
        } else if ((lead & 0xF8) == 0xF0) {
            codePoint = lead & 0x07;
            extra = 3;
        } else {
            out.push_back(static_cast<char16_t>(0xFFFD));
            ++index;
            continue;
        }
        if (extra != 0 && index + extra >= input.size()) {
            out.push_back(static_cast<char16_t>(0xFFFD));
            break;
        }
        bool valid = true;
        for (size_t offset = 1; offset <= extra; ++offset) {
            const unsigned char next =
                static_cast<unsigned char>(input[index + offset]);
            if ((next & 0xC0) != 0x80) {
                valid = false;
                break;
            }
            codePoint = (codePoint << 6) | (next & 0x3F);
        }
        if (!valid) {
            out.push_back(static_cast<char16_t>(0xFFFD));
            ++index;
            continue;
        }
        index += extra + 1;
        if (codePoint <= 0xFFFF) {
            if (codePoint >= 0xD800 && codePoint <= 0xDFFF) {
                codePoint = 0xFFFD;
            }
            out.push_back(static_cast<char16_t>(codePoint));
        } else if (codePoint <= 0x10FFFF) {
            codePoint -= 0x10000;
            out.push_back(static_cast<char16_t>(0xD800 + (codePoint >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00 + (codePoint & 0x3FF)));
        } else {
            out.push_back(static_cast<char16_t>(0xFFFD));
        }
    }
    return out;
}

std::string utf8FromUtf16(std::u16string_view input) {
    std::string out;
    out.reserve(input.size());
    for (size_t index = 0; index < input.size(); ++index) {
        uint32_t codePoint = input[index];
        if (codePoint >= 0xD800 && codePoint <= 0xDBFF &&
            index + 1 < input.size()) {
            const uint32_t low = input[index + 1];
            if (low >= 0xDC00 && low <= 0xDFFF) {
                codePoint = 0x10000 + ((codePoint - 0xD800) << 10) +
                            (low - 0xDC00);
                ++index;
            } else {
                codePoint = 0xFFFD;
            }
        } else if (codePoint >= 0xDC00 && codePoint <= 0xDFFF) {
            codePoint = 0xFFFD;
        }
        if (codePoint < 0x80) {
            out.push_back(static_cast<char>(codePoint));
        } else if (codePoint < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (codePoint >> 6)));
            out.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
        } else if (codePoint < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (codePoint >> 12)));
            out.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (codePoint >> 18)));
            out.push_back(static_cast<char>(0x80 | ((codePoint >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
        }
    }
    return out;
}

uint64_t allocateHostGuestMemory(const void* source, size_t size,
                                 bool writable) {
    const size_t allocationSize = size == 0 ? 1U : size;
    if (allocationSize > (1U << 30)) return 0;
    void* memory = std::malloc(allocationSize);
    if (memory == nullptr) return 0;
    if (source != nullptr && size != 0) {
        std::memcpy(memory, source, size);
        if (size < allocationSize) {
            std::memset(static_cast<uint8_t*>(memory) + size, 0,
                        allocationSize - size);
        }
    } else {
        std::memset(memory, 0, allocationSize);
    }
    const uint64_t address = reinterpret_cast<uint64_t>(memory);
    mosaic::exec::registerHostReadableRange(address, allocationSize);
    if (writable) {
        mosaic::exec::registerHostWritableRange(address, allocationSize);
    }
    return address;
}

void resetStringCachesLocked(Object& object) {
    object.cStringBuffer = 0;
    object.utf16Buffer = 0;
    object.utf16Length = 0;
}

uint64_t ensureStringCStringLocked(Object& object) {
    if (object.cStringBuffer != 0) return object.cStringBuffer;
    const uint64_t address = allocateHostGuestMemory(
        object.text.c_str(), object.text.size() + 1U, false);
    if (address != 0) object.cStringBuffer = address;
    return address;
}

uint64_t ensureStringUtf16Locked(Object& object) {
    if (object.utf16Buffer != 0) return object.utf16Buffer;
    const std::u16string units = utf16FromUtf8(object.text);
    const size_t byteLength = units.size() * sizeof(char16_t);
    const uint64_t address = allocateHostGuestMemory(
        byteLength == 0 ? nullptr : units.data(), byteLength, false);
    if (address != 0) {
        object.utf16Buffer = address;
        object.utf16Length = units.size();
    }
    return address;
}

void assignStringTextLocked(Object& object, std::string text) {
    object.text = std::move(text);
    resetStringCachesLocked(object);
}

void retainObjectLocked(State& value, uint64_t address) {
    const auto found = value.objects.find(address);
    if (found != value.objects.end() && !found->second.immortal) {
        ++found->second.retainCount;
    }
}

void releaseObjectLocked(State& value, uint64_t address) {
    const auto found = value.objects.find(address);
    if (found != value.objects.end() && !found->second.immortal) {
        if (found->second.retainCount > 1) --found->second.retainCount;
        else value.objects.erase(found);
    }
}

constexpr uint32_t kCFStringEncodingMacRoman = 0x0000U;
constexpr uint32_t kCFStringEncodingISOLatin1 = 0x0201U;
constexpr uint32_t kCFStringEncodingWindowsLatin1 = 0x0500U;
constexpr uint32_t kCFStringEncodingASCII = 0x0600U;
constexpr uint32_t kCFStringEncodingUnicode = 0x0100U;
constexpr uint32_t kCFStringEncodingUTF8 = 0x08000100U;
constexpr uint32_t kCFStringEncodingUTF16BE = 0x10000100U;
constexpr uint32_t kCFStringEncodingUTF16LE = 0x14000100U;
constexpr uint32_t kCFStringEncodingUTF32 = 0x0c000100U;
constexpr uint32_t kCFStringEncodingUTF32BE = 0x18000100U;
constexpr uint32_t kCFStringEncodingUTF32LE = 0x1c000100U;

uint64_t nsStringEncodingFromCF(uint32_t encoding) {
    switch (encoding) {
        case kCFStringEncodingMacRoman: return 30;
        case kCFStringEncodingASCII: return 1;
        case kCFStringEncodingUnicode: return 10;
        case kCFStringEncodingISOLatin1: return 5;
        case kCFStringEncodingWindowsLatin1: return 12;
        case kCFStringEncodingUTF8: return 4;
        case kCFStringEncodingUTF16BE: return 0x90000100ULL;
        case kCFStringEncodingUTF16LE: return 0x94000100ULL;
        case kCFStringEncodingUTF32: return 0x8c000100ULL;
        case kCFStringEncodingUTF32BE: return 0x98000100ULL;
        case kCFStringEncodingUTF32LE: return 0x9c000100ULL;
        case 0x0B01U: return 2;
        case 0x0BFFU: return 7;
        default: return encoding;
    }
}

uint32_t cfStringEncodingFromNS(uint64_t encoding) {
    switch (encoding) {
        case 1: return kCFStringEncodingASCII;
        case 2: return 0x0B01U;
        case 4: return kCFStringEncodingUTF8;
        case 5: return kCFStringEncodingISOLatin1;
        case 7: return 0x0BFFU;
        case 10: return kCFStringEncodingUnicode;
        case 12: return kCFStringEncodingWindowsLatin1;
        case 30: return kCFStringEncodingMacRoman;
        case 0x90000100ULL: return kCFStringEncodingUTF16BE;
        case 0x94000100ULL: return kCFStringEncodingUTF16LE;
        case 0x8c000100ULL: return kCFStringEncodingUTF32;
        case 0x98000100ULL: return kCFStringEncodingUTF32BE;
        case 0x9c000100ULL: return kCFStringEncodingUTF32LE;
        default: return static_cast<uint32_t>(encoding);
    }
}

const char* cfStringEncodingName(uint32_t encoding) {
    switch (encoding) {
        case kCFStringEncodingMacRoman: return "macroman";
        case kCFStringEncodingASCII: return "ASCII";
        case kCFStringEncodingUnicode: return "Unicode";
        case kCFStringEncodingISOLatin1: return "ISOLatin1";
        case kCFStringEncodingWindowsLatin1: return "windowsLatin1";
        case kCFStringEncodingUTF8: return "UTF-8";
        case kCFStringEncodingUTF16BE: return "UTF-16BE";
        case kCFStringEncodingUTF16LE: return "UTF-16LE";
        case kCFStringEncodingUTF32: return "UTF-32";
        case kCFStringEncodingUTF32BE: return "UTF-32BE";
        case kCFStringEncodingUTF32LE: return "UTF-32LE";
        case 0x0B01U: return "NextStepLatin";
        case 0x0BFFU: return "NonLossyASCII";
        default: return nullptr;
    }
}

std::string decodeBytesToUtf8(const uint8_t* bytes, size_t length,
                              uint32_t encoding) {
    if (length == 0 || bytes == nullptr) return {};
    if (encoding == kCFStringEncodingUnicode ||
        encoding == kCFStringEncodingUTF16BE ||
        encoding == kCFStringEncodingUTF16LE) {
        const bool bigEndian = encoding == kCFStringEncodingUTF16BE;
        std::u16string units;
        units.reserve(length / 2);
        for (size_t index = 0; index + 1 < length; index += 2) {
            const uint16_t unit = bigEndian
                ? static_cast<uint16_t>((bytes[index] << 8) | bytes[index + 1])
                : static_cast<uint16_t>(bytes[index] |
                                        (bytes[index + 1] << 8));
            if (index == 0 && unit == 0xFEFF) continue;
            units.push_back(static_cast<char16_t>(unit));
        }
        return utf8FromUtf16(units);
    }
    if (encoding == kCFStringEncodingUTF32 ||
        encoding == kCFStringEncodingUTF32BE ||
        encoding == kCFStringEncodingUTF32LE) {
        const bool bigEndian = encoding == kCFStringEncodingUTF32BE;
        std::u16string units;
        for (size_t index = 0; index + 3 < length; index += 4) {
            uint32_t codePoint = 0;
            if (bigEndian) {
                codePoint = (static_cast<uint32_t>(bytes[index]) << 24) |
                            (static_cast<uint32_t>(bytes[index + 1]) << 16) |
                            (static_cast<uint32_t>(bytes[index + 2]) << 8) |
                            static_cast<uint32_t>(bytes[index + 3]);
            } else {
                codePoint = static_cast<uint32_t>(bytes[index]) |
                            (static_cast<uint32_t>(bytes[index + 1]) << 8) |
                            (static_cast<uint32_t>(bytes[index + 2]) << 16) |
                            (static_cast<uint32_t>(bytes[index + 3]) << 24);
            }
            if (index == 0 && codePoint == 0xFEFF) continue;
            if (codePoint <= 0xFFFF) {
                if (codePoint >= 0xD800 && codePoint <= 0xDFFF) {
                    codePoint = 0xFFFD;
                }
                units.push_back(static_cast<char16_t>(codePoint));
            } else if (codePoint <= 0x10FFFF) {
                codePoint -= 0x10000;
                units.push_back(static_cast<char16_t>(0xD800 + (codePoint >> 10)));
                units.push_back(static_cast<char16_t>(0xDC00 + (codePoint & 0x3FF)));
            } else {
                units.push_back(static_cast<char16_t>(0xFFFD));
            }
        }
        return utf8FromUtf16(units);
    }
    if (encoding == kCFStringEncodingMacRoman ||
        encoding == kCFStringEncodingISOLatin1 ||
        encoding == kCFStringEncodingWindowsLatin1) {
        std::u16string units;
        units.reserve(length);
        for (size_t index = 0; index < length; ++index) {
            units.push_back(static_cast<char16_t>(bytes[index]));
        }
        return utf8FromUtf16(units);
    }
    return std::string(reinterpret_cast<const char*>(bytes), length);
}

int uuidHexNibble(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return 10 + (ch - 'a');
    if (ch >= 'A' && ch <= 'F') return 10 + (ch - 'A');
    return -1;
}

bool parseUuidString(std::string_view text, std::vector<uint8_t>& out) {
    size_t begin = 0;
    size_t end = text.size();
    while (begin < end &&
           (text[begin] == ' ' || text[begin] == '\t' ||
            text[begin] == '\n' || text[begin] == '\r')) {
        ++begin;
    }
    while (end > begin &&
           (text[end - 1] == ' ' || text[end - 1] == '\t' ||
            text[end - 1] == '\n' || text[end - 1] == '\r')) {
        --end;
    }
    if (end - begin >= 2 && text[begin] == '{' && text[end - 1] == '}') {
        ++begin;
        --end;
    }
    std::vector<uint8_t> bytes;
    int high = -1;
    for (size_t index = begin; index < end; ++index) {
        const char ch = text[index];
        if (ch == '-' || ch == ' ' || ch == '_') continue;
        const int nibble = uuidHexNibble(ch);
        if (nibble < 0) return false;
        if (high < 0) {
            high = nibble;
        } else {
            bytes.push_back(static_cast<uint8_t>((high << 4) | nibble));
            high = -1;
            if (bytes.size() > 16) return false;
        }
    }
    if (high >= 0 || bytes.size() != 16) return false;
    out = std::move(bytes);
    return true;
}

std::string formatUuidString(const std::vector<uint8_t>& bytes) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(36);
    for (size_t index = 0; index < 16; ++index) {
        if (index == 4 || index == 6 || index == 8 || index == 10) {
            out.push_back('-');
        }
        const uint8_t byte = index < bytes.size() ? bytes[index] : 0;
        out.push_back(kHex[byte >> 4]);
        out.push_back(kHex[byte & 0x0F]);
    }
    return out;
}

uint64_t hashBytes(uint64_t hash, const void* data, size_t size) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    for (size_t index = 0; index < size; ++index) {
        hash ^= bytes[index];
        hash *= 1099511628211ULL;
    }
    return hash;
}

uint64_t hashCoreFoundationObjectLocked(const State& value, uint64_t address) {
    const auto found = value.objects.find(address);
    if (found == value.objects.end()) {
        return hashBytes(1469598103934665603ULL, &address, sizeof(address));
    }
    const Object& object = found->second;
    uint64_t hash = 1469598103934665603ULL;
    switch (object.kind) {
        case ObjectKind::String:
        case ObjectKind::URL:
        case ObjectKind::Bundle:
        case ObjectKind::Locale:
            return hashBytes(hash, object.text.data(), object.text.size());
        case ObjectKind::Array:
        case ObjectKind::Set:
            for (const uint64_t entry : object.values) {
                const uint64_t entryHash = hashCoreFoundationObjectLocked(value, entry);
                hash = hashBytes(hash, &entryHash, sizeof(entryHash));
            }
            return hash;
        case ObjectKind::Dictionary: {
            uint64_t combined = 0;
            for (const auto& entry : object.entries) {
                uint64_t entryHash =
                    hashCoreFoundationObjectLocked(value, entry.first);
                const uint64_t valueHash =
                    hashCoreFoundationObjectLocked(value, entry.second);
                entryHash = hashBytes(entryHash, &valueHash,
                                      sizeof(valueHash));
                combined += entryHash;
            }
            return hashBytes(hash, &combined, sizeof(combined));
        }
        case ObjectKind::Boolean: {
            const uint8_t flag = object.booleanValue ? 1 : 0;
            return hashBytes(hash, &flag, sizeof(flag));
        }
        case ObjectKind::Number: {
            const double numeric = object.numberIsFloat
                ? object.doubleValue : static_cast<double>(object.numberValue);
            return hashBytes(hash, &numeric, sizeof(numeric));
        }
        case ObjectKind::Data:
        case ObjectKind::UUID:
            return hashBytes(hash, object.bytes.data(), object.bytes.size());
        case ObjectKind::Date:
            return hashBytes(hash, &object.doubleValue, sizeof(object.doubleValue));
        default:
            return hashBytes(hash, &address, sizeof(address));
    }
}

bool characterSetContains(int64_t predefined, uint16_t ch) {
    const auto isWhitespace = [](uint16_t unit) {
        return unit == ' ' || unit == '\t' || unit == 0x00A0 ||
               unit == 0x1680 || (unit >= 0x2000 && unit <= 0x200A) ||
               unit == 0x202F || unit == 0x205F || unit == 0x3000;
    };
    const auto isNewline = [](uint16_t unit) {
        return unit == '\n' || unit == '\r' || unit == 0x000B ||
               unit == 0x000C || unit == 0x0085 || unit == 0x2028 ||
               unit == 0x2029;
    };
    const auto isAsciiLetter = [](uint16_t unit) {
        return (unit >= 'a' && unit <= 'z') || (unit >= 'A' && unit <= 'Z');
    };
    const auto isDigit = [](uint16_t unit) {
        return unit >= '0' && unit <= '9';
    };
    switch (predefined) {
        case 1:  // kCFCharacterSetControl
            return ch < 0x20 || (ch >= 0x7F && ch <= 0x9F);
        case 2:  // kCFCharacterSetWhitespace
            return isWhitespace(ch);
        case 3:  // kCFCharacterSetWhitespaceAndNewline
            return isWhitespace(ch) || isNewline(ch);
        case 4:  // kCFCharacterSetDecimalDigit
            return isDigit(ch);
        case 5:  // kCFCharacterSetLetter
            return isAsciiLetter(ch) ||
                   (ch >= 0x00C0 && ch <= 0x02AF && ch != 0x00D7 && ch != 0x00F7);
        case 6:  // kCFCharacterSetLowercaseLetter
            return (ch >= 'a' && ch <= 'z') ||
                   (ch >= 0x00E0 && ch <= 0x00FF && ch != 0x00F7);
        case 7:  // kCFCharacterSetUppercaseLetter
            return (ch >= 'A' && ch <= 'Z') ||
                   (ch >= 0x00C0 && ch <= 0x00DE && ch != 0x00D7);
        case 8:  // kCFCharacterSetNonBaseCharacterSet
            return ch >= 0x0300 && ch <= 0x036F;
        case 9:  // kCFCharacterSetAlphanumeric
            return isDigit(ch) || isAsciiLetter(ch);
        case 10: // kCFCharacterSetDecomposable
            return false;
        case 11: // kCFCharacterSetIllegal
            return ch == 0xFFFE || ch == 0xFFFF ||
                   (ch >= 0xFDD0 && ch <= 0xFDEF);
        case 12: // kCFCharacterSetPunctuation
            return ch < 0x80 &&
                   std::ispunct(static_cast<unsigned char>(ch)) != 0;
        case 13: // kCFCharacterSetCapitalizedLetter
            return ch >= 'A' && ch <= 'Z';
        case 14: // kCFCharacterSetSymbol
            return ch == '$' || ch == '+' || ch == '<' || ch == '=' ||
                   ch == '>' || ch == '^' || ch == '`' || ch == '|' ||
                   ch == '~';
        case 15: // kCFCharacterSetNewline
            return isNewline(ch);
        default:
            return false;
    }
}

bool tokenSeparator(char16_t unit) {
    return unit == ' ' || unit == '\t' || unit == '\n' || unit == '\r' ||
           unit == 0x000B || unit == 0x000C || unit == 0x00A0 ||
           unit == 0x2028 || unit == 0x2029 || unit == 0x3000;
}

std::string preferenceComponent(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t address,
    std::string_view fallback) {
    std::string text;
    if (address != 0 && stringValue(frame, address, text) && !text.empty()) {
        return text;
    }
    return std::string(fallback);
}

std::string preferenceCompositeKey(const std::string& application,
                                   const std::string& user,
                                   const std::string& host,
                                   const std::string& key) {
    std::string composite;
    composite.reserve(application.size() + user.size() + host.size() +
                      key.size() + 3U);
    composite.append(application);
    composite.push_back('\x1F');
    composite.append(user);
    composite.push_back('\x1F');
    composite.append(host);
    composite.push_back('\x1F');
    composite.append(key);
    return composite;
}

uint64_t copyPreferenceValueLocked(State& value,
                                   const std::string& composite) {
    const auto found = value.preferences.find(composite);
    if (found == value.preferences.end()) return 0;
    const uint64_t stored = found->second;
    retainObjectLocked(value, stored);
    return stored;
}

void setPreferenceValueLocked(State& value, const std::string& composite,
                              uint64_t object) {
    const auto existing = value.preferences.find(composite);
    if (object == 0) {
        if (existing != value.preferences.end()) {
            const uint64_t old = existing->second;
            value.preferences.erase(existing);
            releaseObjectLocked(value, old);
        }
        return;
    }
    if (existing != value.preferences.end()) {
        const uint64_t old = existing->second;
        existing->second = object;
        retainObjectLocked(value, object);
        releaseObjectLocked(value, old);
    } else {
        value.preferences.emplace(composite, object);
        retainObjectLocked(value, object);
    }
}

core::Status bindCall(std::string_view symbolName,
                      exec::AArch64HostCallBridge& bridge,
                      uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(symbolName));
    return bindWin32ProviderCall("CoreFoundation", symbolName, bridge,
        [symbol](auto& frame) -> core::Status {
            if (symbol == "CFAbsoluteTimeGetCurrent") {
                constexpr double kCFAbsoluteTimeIntervalSince1970 = 978307200.0;
                const double unixSeconds = std::chrono::duration<double>(
                    std::chrono::system_clock::now().time_since_epoch()).count();
                const double absoluteTime = unixSeconds - kCFAbsoluteTimeIntervalSince1970;
                static_assert(sizeof(absoluteTime) == sizeof(frame.vectors[0][0]));
                std::memcpy(&frame.vectors[0][0], &absoluteTime, sizeof(absoluteTime));
                frame.vectors[0][1] = 0;
                return core::Status::ok();
            }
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
            if (symbol == "_CFGetProgname") {
                std::lock_guard lock(state().mutex);
                const std::string name = "Xcode";
                const uint64_t text = state().allocate(name.size() + 1, 1);
                if (text == 0) { frame.generalPurpose[0] = 0; return core::Status::ok(); }
                std::memcpy(reinterpret_cast<void*>(text), name.c_str(), name.size() + 1);
                frame.generalPurpose[0] = text;
                return core::Status::ok();
            }
            if (symbol == "_CFStringGetLength2" ||
                symbol == "CFStringGetLength") {
                std::string text;
                if (!stringValue(frame, frame.generalPurpose[0], text)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                frame.generalPurpose[0] = utf16FromUtf8(text).size();
                return core::Status::ok();
            }
            if (symbol == "_CFBundleCopyInfoPlistURL") {
                std::string bundlePath;
                if (!objectText(frame.generalPurpose[0], ObjectKind::Bundle,
                                bundlePath)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                std::lock_guard lock(state().mutex);
                const std::string plist = (std::filesystem::path(bundlePath) /
                    "Contents" / "Info.plist").generic_string();
                frame.generalPurpose[0] = state().createURL(plist);
                return core::Status::ok();
            }
            if (symbol == "_CFBundleCreateFilteredInfoPlist") {
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] = state().createDictionary();
                return core::Status::ok();
            }
            if (symbol == "_CFBundleCreateWithExecutableURLIfLooksLikeBundle") {
                std::string executable;
                if (!objectText(frame.generalPurpose[1], ObjectKind::URL,
                                executable)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                std::string bundlePath;
                const auto marker = executable.rfind(".app");
                if (marker != std::string::npos &&
                    (marker + 4 == executable.size() ||
                     executable[marker + 4] == '/' ||
                     executable[marker + 4] == '\\')) {
                    bundlePath = executable.substr(0, marker + 4);
                }
                if (bundlePath.empty()) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] = state().createBundle(bundlePath);
                return core::Status::ok();
            }
            if (symbol == "_CFBundleFlushBundleCaches") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "_CFCopySystemVersionDictionary" ||
                symbol == "_CFCopyServerVersionDictionary") {
                std::lock_guard lock(state().mutex);
                const uint64_t product = state().createString("macOS", true);
                const uint64_t version = state().createString("27.3", true);
                const uint64_t build = state().createString("27C", true);
                std::vector<std::pair<uint64_t, uint64_t>> entries;
                auto addEntry = [&](const char* key, uint64_t value) {
                    if (value == 0) return;
                    const uint64_t keyObject = state().createString(key, true);
                    if (keyObject != 0) entries.emplace_back(keyObject, value);
                };
                addEntry("ProductName", product);
                addEntry("ProductVersion", version);
                addEntry("ProductBuildVersion", build);
                frame.generalPurpose[0] = state().createDictionary(std::move(entries));
                return core::Status::ok();
            }
            if (symbol == "_CFRuntimeCreateInstance") {
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] = state().createOpaque();
                return core::Status::ok();
            }
            if (symbol == "_CFRuntimeRegisterClass") {
                frame.generalPurpose[0] = 0x4d53434600ffULL;
                return core::Status::ok();
            }
            if (symbol == "__CFRecordAllocationEvent") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "CFBundleGetMainBundle") {
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] = state().mainBundle;
                return core::Status::ok();
            }
            if (symbol == "CFBundleGetIdentifier") {
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] = frame.generalPurpose[0] == state().mainBundle
                    ? state().bundleIdentifier : 0;
                return core::Status::ok();
            }
            if (symbol == "CFBundleCreate" || symbol == "_CFBundleCreateUnique") {
                std::string path;
                if (!objectText(frame.generalPurpose[1], ObjectKind::URL, path)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] = state().createBundle(std::move(path));
                return core::Status::ok();
            }
            if (symbol == "CFBundleCopyBuiltInPlugInsURL" ||
                symbol == "CFBundleCopyBundleURL" ||
                symbol == "CFBundleCopyExecutableURL" ||
                symbol == "CFBundleCopyResourcesDirectoryURL") {
                std::string bundlePath;
                if (!objectText(frame.generalPurpose[0], ObjectKind::Bundle, bundlePath)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                std::string path;
                if (symbol == "CFBundleCopyBundleURL") path = bundlePath;
                else if (symbol == "CFBundleCopyExecutableURL") {
                    std::lock_guard lock(state().mutex);
                    path = state().executablePath;
                } else if (symbol == "CFBundleCopyResourcesDirectoryURL") {
                    path = (std::filesystem::path(bundlePath) / "Contents" / "Resources").generic_string();
                } else {
                    path = (std::filesystem::path(bundlePath) / "Contents" / "PlugIns").generic_string();
                }
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] = state().createURL(std::move(path));
                return core::Status::ok();
            }
            if (symbol == "_CFBundleCopyBundleURLForExecutableURL") {
                std::string executable;
                if (!objectText(frame.generalPurpose[0], ObjectKind::URL,
                                executable)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                // Both layouts occur: Foo.app/Foo (iOS) and
                // Foo.app/Contents/MacOS/Foo (macOS). The bundle is the
                // innermost enclosing .app directory.
                std::string bundlePath;
                const auto marker = executable.rfind(".app");
                if (marker != std::string::npos &&
                    (marker + 4 == executable.size() ||
                     executable[marker + 4] == '/' ||
                     executable[marker + 4] == '\\')) {
                    bundlePath = executable.substr(0, marker + 4);
                }
                std::lock_guard lock(state().mutex);
                if (bundlePath.empty()) bundlePath = state().bundlePath;
                frame.generalPurpose[0] = state().createURL(std::move(bundlePath));
                return core::Status::ok();
            }
            if (symbol == "CFURLCopyAbsoluteURL") {
                std::string path;
                if (!objectText(frame.generalPurpose[0], ObjectKind::URL, path)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] = state().createURL(std::move(path));
                return core::Status::ok();
            }
            if (symbol == "CFURLCreateFromFileSystemRepresentation") {
                const size_t length = static_cast<size_t>(frame.generalPurpose[2]);
                const auto* bytes = readableGuestBytes(frame, frame.generalPurpose[1], length);
                if (bytes == nullptr && length != 0) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "CFURL file-system representation is unmapped");
                }
                std::string path(reinterpret_cast<const char*>(bytes), length);
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] = state().createURL(std::move(path));
                return core::Status::ok();
            }
            if (symbol == "CFURLCreateWithFileSystemPath" || symbol == "CFURLCreateWithString") {
                std::string path;
                if (!stringValue(frame, frame.generalPurpose[1], path)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] = state().createURL(std::move(path));
                return core::Status::ok();
            }
            if (symbol == "CFURLCopyFileSystemPath" || symbol == "CFURLGetString") {
                std::string path;
                if (!objectText(frame.generalPurpose[0], ObjectKind::URL, path)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] = state().createString(std::move(path));
                return core::Status::ok();
            }
            if (symbol == "CFURLGetFileSystemRepresentation") {
                std::string path;
                if (!objectText(frame.generalPurpose[0], ObjectKind::URL, path)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const size_t capacity = static_cast<size_t>(frame.generalPurpose[3]);
                if (frame.generalPurpose[2] == 0 || capacity == 0 || path.size() + 1U > capacity) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                auto* destination = writableGuestBytes(frame, frame.generalPurpose[2], capacity);
                if (destination == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "CFURL file-system destination is unmapped");
                }
                std::memcpy(destination, path.c_str(), path.size() + 1U);
                frame.generalPurpose[0] = 1;
                return core::Status::ok();
            }
            if (symbol == "CFArrayCreate") {
                const uint64_t valuesAddress = frame.generalPurpose[1];
                const int64_t count = static_cast<int64_t>(frame.generalPurpose[2]);
                if (count < 0 || count > (1 << 20)) {
                    return core::Status::error(core::StatusCode::InvalidArgument,
                                               "CFArrayCreate count is outside the supported range");
                }
                std::vector<uint64_t> values(static_cast<size_t>(count));
                if (count != 0) {
                    if (valuesAddress == 0) {
                        return core::Status::error(core::StatusCode::InvalidArgument,
                                                   "CFArrayCreate values are null for a non-empty array");
                    }
                    const size_t byteCount = values.size() * sizeof(uint64_t);
                    const auto* source = readableGuestBytes(frame, valuesAddress, byteCount);
                    if (source == nullptr) {
                        return core::Status::error(core::StatusCode::InvalidFormat,
                                                   "CFArrayCreate values are unmapped");
                    }
                    std::memcpy(values.data(), source, byteCount);
                }
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] = state().createArray(std::move(values));
                return frame.generalPurpose[0] != 0
                    ? core::Status::ok()
                    : core::Status::error(core::StatusCode::InternalError,
                                          "CoreFoundation guest arena is exhausted");
            }
            if (symbol == "CFArrayGetCount") {
                {
                    std::lock_guard lock(state().mutex);
                    const auto found = state().objects.find(frame.generalPurpose[0]);
                    if (found != state().objects.end() &&
                        found->second.kind == ObjectKind::Array) {
                        frame.generalPurpose[0] = found->second.values.size();
                        return core::Status::ok();
                    }
                }
                if (win32FoundationObjectCategory(frame.generalPurpose[0]) ==
                    Win32FoundationObjectCategory::Array) {
                    frame.generalPurpose[0] =
                        win32FoundationArrayCount(frame.generalPurpose[0]);
                    return core::Status::ok();
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "CFArrayGetValueAtIndex") {
                const size_t index = static_cast<size_t>(frame.generalPurpose[1]);
                {
                    std::lock_guard lock(state().mutex);
                    const auto found = state().objects.find(frame.generalPurpose[0]);
                    if (found != state().objects.end() &&
                        found->second.kind == ObjectKind::Array) {
                        frame.generalPurpose[0] =
                            index < found->second.values.size()
                            ? found->second.values[index] : 0;
                        return core::Status::ok();
                    }
                }
                uint64_t value = 0;
                frame.generalPurpose[0] =
                    win32FoundationArrayValue(frame.generalPurpose[0], index, value)
                    ? value : 0;
                return core::Status::ok();
            }
            if (symbol == "CFDictionaryGetTypeID") {
                frame.generalPurpose[0] = kDictionaryTypeId;
                return core::Status::ok();
            }
            if (symbol == "CFDictionaryCreateMutable") {
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] = state().createDictionary();
                return frame.generalPurpose[0] != 0
                    ? core::Status::ok()
                    : core::Status::error(core::StatusCode::InternalError,
                                          "CoreFoundation guest arena is exhausted");
            }
            if (symbol == "CFDictionaryAddValue" ||
                symbol == "CFDictionarySetValue") {
                const uint64_t dictionary = frame.generalPurpose[0];
                const uint64_t key = frame.generalPurpose[1];
                const uint64_t value = frame.generalPurpose[2];
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(dictionary);
                if (found == state().objects.end() ||
                    found->second.kind != ObjectKind::Dictionary) {
                    return core::Status::error(core::StatusCode::InvalidArgument,
                                               "CFDictionaryAddValue requires a Mosaic dictionary");
                }
                auto& entries = found->second.entries;
                const auto existing = std::find_if(entries.begin(), entries.end(),
                    [&](const auto& entry) {
                        return dictionaryKeysEqualLocked(state(), entry.first, key);
                    });
                if (existing == entries.end()) entries.emplace_back(key, value);
                else existing->second = value;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "CFDictionaryGetValue") {
                const uint64_t dictionary = frame.generalPurpose[0];
                const uint64_t key = frame.generalPurpose[1];
                {
                    std::lock_guard lock(state().mutex);
                    const auto found = state().objects.find(dictionary);
                    if (found != state().objects.end() &&
                        found->second.kind == ObjectKind::Dictionary) {
                        const auto existing = std::find_if(found->second.entries.begin(),
                            found->second.entries.end(), [&](const auto& entry) {
                                return dictionaryKeysEqualLocked(state(), entry.first, key);
                            });
                        frame.generalPurpose[0] = existing == found->second.entries.end()
                            ? 0 : existing->second;
                        return core::Status::ok();
                    }
                }
                if (win32FoundationObjectCategory(dictionary) ==
                    Win32FoundationObjectCategory::Dictionary) {
                    std::string keyText;
                    if (stringValue(frame, key, keyText)) {
                        uint64_t value = 0;
                        if (win32FoundationDictionaryTextValue(dictionary, keyText, value)) {
                            frame.generalPurpose[0] = value;
                            return core::Status::ok();
                        }
                    }
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "CFNumberGetValue") {
                int64_t value = 0;
                double doubleValue = 0.0;
                bool isFloat = false;
                {
                    std::lock_guard lock(state().mutex);
                    const auto found = state().objects.find(frame.generalPurpose[0]);
                    if (found == state().objects.end() ||
                        found->second.kind != ObjectKind::Number) {
                        frame.generalPurpose[0] = 0;
                        return core::Status::ok();
                    }
                    value = found->second.numberValue;
                    doubleValue = found->second.doubleValue;
                    isFloat = found->second.numberIsFloat;
                }
                const uint64_t destinationAddress = frame.generalPurpose[2];
                if (destinationAddress == 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const int type = static_cast<int>(frame.generalPurpose[1]);
                size_t size = 0;
                if (type == 1 || type == 7) size = 1;
                else if (type == 2 || type == 8) size = 2;
                else if (type == 3 || type == 9 || type == 12) size = 4;
                else if (type == 4 || type == 10 || type == 11 || type == 14 ||
                         type == 15 || type == 16 || type == 6 || type == 13) size = 8;
                else if (type == 5) size = 4;
                if (size == 0) { frame.generalPurpose[0] = 0; return core::Status::ok(); }
                auto* destination = writableGuestBytes(frame, destinationAddress, size);
                if (destination == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "CFNumberGetValue destination is unmapped");
                }
                if (type == 5 || type == 12) {
                    const float converted = static_cast<float>(isFloat
                        ? doubleValue : static_cast<double>(value));
                    std::memcpy(destination, &converted, sizeof(converted));
                } else if (type == 6 || type == 13 || type == 16) {
                    const double converted = isFloat
                        ? doubleValue : static_cast<double>(value);
                    std::memcpy(destination, &converted, sizeof(converted));
                } else {
                    std::memcpy(destination, &value, size);
                }
                frame.generalPurpose[0] = 1;
                return core::Status::ok();
            }
            if (symbol == "CFStringCompare") {
                std::string lhs;
                std::string rhs;
                if (!stringValue(frame, frame.generalPurpose[0], lhs) ||
                    !stringValue(frame, frame.generalPurpose[1], rhs)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const int64_t comparison = lhs < rhs ? -1 : (lhs > rhs ? 1 : 0);
                frame.generalPurpose[0] = static_cast<uint64_t>(comparison);
                return core::Status::ok();
            }
            if (symbol == "CFStringGetMaximumSizeOfFileSystemRepresentation") {
                std::string value;
                if (!stringValue(frame, frame.generalPurpose[0], value)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                uint64_t units = 0;
                for (const unsigned char ch : value) {
                    units += (ch & 0xC0) == 0x80 ? 0 : 1;
                }
                frame.generalPurpose[0] = units * 3U + 1U;
                return core::Status::ok();
            }
            if (symbol == "CFStringGetFileSystemRepresentation") {
                std::string value;
                if (!stringValue(frame, frame.generalPurpose[0], value)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const size_t capacity = static_cast<size_t>(frame.generalPurpose[2]);
                if (frame.generalPurpose[1] == 0 || capacity == 0 ||
                    value.size() + 1U > capacity) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                auto* destination = writableGuestBytes(
                    frame, frame.generalPurpose[1], capacity);
                if (destination == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "CFStringGetFileSystemRepresentation destination is unmapped");
                }
                std::memcpy(destination, value.c_str(), value.size() + 1U);
                frame.generalPurpose[0] = 1;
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
            if (symbol == "CFErrorGetTypeID") {
                frame.generalPurpose[0] = kErrorTypeId;
                return core::Status::ok();
            }
            if (symbol == "CFErrorGetDomain" ||
                symbol == "CFErrorCopyUserInfo" ||
                symbol == "CFErrorGetCode") {
                const uint64_t error = frame.generalPurpose[0];
                uint64_t result = 0;
                bool found = false;
                {
                    std::lock_guard lock(state().mutex);
                    const auto object = state().objects.find(error);
                    if (object != state().objects.end() &&
                        object->second.kind == ObjectKind::Error) {
                        if (symbol == "CFErrorGetDomain") {
                            result = object->second.domainObject;
                        } else if (symbol == "CFErrorCopyUserInfo") {
                            result = object->second.userInfoObject;
                        } else {
                            result = static_cast<uint64_t>(object->second.numberValue);
                        }
                        found = true;
                    }
                }
                if (!found && error != 0) {
                    std::string foundationDomain;
                    int64_t foundationCode = 0;
                    uint64_t foundationUserInfo = 0;
                    if (win32FoundationErrorInfo(error, foundationDomain,
                                                 foundationCode,
                                                 foundationUserInfo)) {
                        if (symbol == "CFErrorGetDomain") {
                            result = foundationDomain.empty()
                                ? 0 : win32FoundationStringConstant(foundationDomain);
                        } else if (symbol == "CFErrorCopyUserInfo") {
                            result = foundationUserInfo != 0
                                ? foundationUserInfo
                                : win32FoundationEmptyDictionary();
                        } else {
                            result = static_cast<uint64_t>(foundationCode);
                        }
                        found = true;
                    }
                }
                if (!found && error != 0) {
                    // CFError is toll-free bridged to NSError. Swift's native
                    // NSError layout stores code at +0x10, domain at +0x18 and
                    // userInfo at +0x20 (see -[__SwiftNativeNSError code]).
                    const uint64_t offset = symbol == "CFErrorGetCode" ? 0x10U
                        : (symbol == "CFErrorGetDomain" ? 0x18U : 0x20U);
                    const uint64_t fieldAddress = error + offset;
                    if (const auto* bytes = readableGuestBytes(
                            frame, fieldAddress, sizeof(uint64_t));
                        bytes != nullptr) {
                        std::memcpy(&result, bytes, sizeof(result));
                        found = true;
                    } else if (mosaic::exec::isHostReadableRange(
                                   fieldAddress, sizeof(uint64_t))) {
                        std::memcpy(&result,
                                    reinterpret_cast<const void*>(fieldAddress),
                                    sizeof(result));
                        found = true;
                    }
                }
                if (std::getenv("MOSAIC_TRACE_CF") != nullptr) {
                    std::string className;
                    uint64_t words[10]{};
                    bool wordsRead = false;
                    bool hostMemory = false;
                    if (error != 0) {
                        if (const auto* bytes = readableGuestBytes(frame, error, sizeof(words));
                            bytes != nullptr) {
                            std::memcpy(words, bytes, sizeof(words));
                            wordsRead = true;
                        } else if (mosaic::exec::isHostReadableRange(error, sizeof(words))) {
                            std::memcpy(words, reinterpret_cast<const void*>(error), sizeof(words));
                            wordsRead = true;
                            hostMemory = true;
                        }
                        if (wordsRead && words[0] != 0) {
                            (void)objc::windowsRuntimeClassName(words[0], className);
                        }
                    }
                    std::fprintf(stderr,
                                 "[MosaicCFError] %s error=0x%llx found=%d result=0x%llx class=%s read=%d host=%d words=%llx,%llx,%llx,%llx,%llx,%llx,%llx,%llx,%llx,%llx\n",
                                 std::string(symbol).c_str(),
                                 static_cast<unsigned long long>(error),
                                 found ? 1 : 0,
                                 static_cast<unsigned long long>(result),
                                 className.c_str(), wordsRead ? 1 : 0,
                                 hostMemory ? 1 : 0,
                                 static_cast<unsigned long long>(words[0]),
                                 static_cast<unsigned long long>(words[1]),
                                 static_cast<unsigned long long>(words[2]),
                                 static_cast<unsigned long long>(words[3]),
                                 static_cast<unsigned long long>(words[4]),
                                 static_cast<unsigned long long>(words[5]),
                                 static_cast<unsigned long long>(words[6]),
                                 static_cast<unsigned long long>(words[7]),
                                 static_cast<unsigned long long>(words[8]),
                                 static_cast<unsigned long long>(words[9]));
                    if (result == 0) {
                        uint64_t fp = frame.calleeSavedGeneralPurpose[10];
                        for (unsigned depth = 0; fp != 0 && depth < 16; ++depth) {
                            uint64_t savedFp = 0;
                            uint64_t savedLr = 0;
                            if (const auto* fpBytes = readableGuestBytes(
                                    frame, fp, sizeof(uint64_t));
                                fpBytes != nullptr) {
                                std::memcpy(&savedFp, fpBytes, sizeof(savedFp));
                            }
                            if (const auto* lrBytes = readableGuestBytes(
                                    frame, fp + 8, sizeof(uint64_t));
                                lrBytes != nullptr) {
                                std::memcpy(&savedLr, lrBytes, sizeof(savedLr));
                            }
                            std::fprintf(stderr,
                                         "[MosaicCFStack] #%u fp=0x%llx lr=0x%llx\n",
                                         depth,
                                         static_cast<unsigned long long>(fp),
                                         static_cast<unsigned long long>(savedLr));
                            if (savedFp == 0 || savedFp == fp) break;
                            fp = savedFp;
                        }
                    }
                    std::fflush(stderr);
                }
                frame.generalPurpose[0] = found ? result : 0;
                return core::Status::ok();
            }
            if (symbol == "CFErrorCreate") {
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] = state().createError(
                    frame.generalPurpose[1],
                    static_cast<int64_t>(frame.generalPurpose[2]),
                    frame.generalPurpose[3]);
                return core::Status::ok();
            }
            if (symbol == "CFErrorCreateWithUserInfoKeysAndValues") {
                const uint64_t keysAddress = frame.generalPurpose[3];
                const uint64_t valuesAddress = frame.generalPurpose[4];
                const uint64_t count = frame.generalPurpose[5];
                std::vector<std::pair<uint64_t, uint64_t>> entries;
                if (count <= (1ULL << 20) && keysAddress != 0 && valuesAddress != 0) {
                    const auto* keys = readableGuestBytes(
                        frame, keysAddress, static_cast<size_t>(count * sizeof(uint64_t)));
                    const auto* values = readableGuestBytes(
                        frame, valuesAddress, static_cast<size_t>(count * sizeof(uint64_t)));
                    if (keys != nullptr && values != nullptr) {
                        for (uint64_t index = 0; index < count; ++index) {
                            uint64_t key = 0;
                            uint64_t value = 0;
                            std::memcpy(&key, keys + index * 8, 8);
                            std::memcpy(&value, values + index * 8, 8);
                            entries.emplace_back(key, value);
                        }
                    }
                }
                std::lock_guard lock(state().mutex);
                const uint64_t userInfo = state().createDictionary(std::move(entries));
                frame.generalPurpose[0] = state().createError(
                    frame.generalPurpose[1],
                    static_cast<int64_t>(frame.generalPurpose[2]),
                    userInfo);
                return core::Status::ok();
            }
            if (symbol == "CFErrorCopyDescription" ||
                symbol == "CFErrorCopyFailureReason" ||
                symbol == "CFErrorCopyRecoverySuggestion") {
                std::string domain;
                int64_t code = 0;
                const uint64_t error = frame.generalPurpose[0];
                {
                    std::lock_guard lock(state().mutex);
                    const auto object = state().objects.find(error);
                    if (object != state().objects.end() &&
                        object->second.kind == ObjectKind::Error) {
                        const auto domainObject =
                            state().objects.find(object->second.domainObject);
                        if (domainObject != state().objects.end() &&
                            domainObject->second.kind == ObjectKind::String) {
                            domain = domainObject->second.text;
                        }
                        code = object->second.numberValue;
                    }
                }
                if (domain.empty() && error != 0) {
                    uint64_t domainObject = 0;
                    const uint64_t fieldAddress = error + 0x18;
                    if (const auto* bytes = readableGuestBytes(
                            frame, fieldAddress, sizeof(uint64_t));
                        bytes != nullptr) {
                        std::memcpy(&domainObject, bytes, sizeof(domainObject));
                    } else if (mosaic::exec::isHostReadableRange(
                                   fieldAddress, sizeof(uint64_t))) {
                        std::memcpy(&domainObject,
                                    reinterpret_cast<const void*>(fieldAddress),
                                    sizeof(domainObject));
                    }
                    if (domainObject != 0) {
                        (void)stringValue(frame, domainObject, domain);
                    }
                }
                if (symbol != "CFErrorCopyDescription" || domain.empty()) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] = state().createString(
                    domain + " " + std::to_string(code));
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
            if (symbol == "CFRunLoopGetCurrent" ||
                symbol == "CFRunLoopGetMain") {
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] = state().ensureRunLoop();
                return core::Status::ok();
            }
            if (symbol == "CFRunLoopGetTypeID") {
                frame.generalPurpose[0] = kRunLoopTypeId;
                return core::Status::ok();
            }
            if (symbol == "CFRunLoopSourceGetTypeID") {
                frame.generalPurpose[0] = kRunLoopSourceTypeId;
                return core::Status::ok();
            }
            if (symbol == "CFRunLoopObserverGetTypeID") {
                frame.generalPurpose[0] = kRunLoopObserverTypeId;
                return core::Status::ok();
            }
            if (symbol == "CFRunLoopRunInMode") {
                uint64_t pendingBlock = 0;
                uint64_t sourceContext = 0;
                bool sourceFound = false;
                bool stopped = false;
                {
                    std::lock_guard lock(state().mutex);
                    if (state().runLoopStopRequested) {
                        state().runLoopStopRequested = false;
                        stopped = true;
                    } else {
                        const uint64_t runLoop = state().ensureRunLoop();
                        auto found = state().objects.find(runLoop);
                        if (found != state().objects.end() &&
                            found->second.kind == ObjectKind::RunLoop) {
                            auto& object = found->second;
                            if (!object.pendingBlocks.empty()) {
                                pendingBlock = object.pendingBlocks.front();
                                object.pendingBlocks.erase(
                                    object.pendingBlocks.begin());
                            } else {
                                for (const uint64_t sourceToken : object.sources) {
                                    auto source =
                                        state().objects.find(sourceToken);
                                    if (source != state().objects.end() &&
                                        source->second.kind ==
                                            ObjectKind::RunLoopSource &&
                                        !source->second.invalidated &&
                                        source->second.signaled) {
                                        source->second.signaled = false;
                                        sourceContext =
                                            source->second.contextAddress;
                                        sourceFound = true;
                                        break;
                                    }
                                }
                            }
                        }
                    }
                }
                if (stopped) {
                    frame.generalPurpose[0] = 2;  // kCFRunLoopRunStopped
                    return core::Status::ok();
                }
                if (pendingBlock != 0) {
                    std::array<uint64_t, 8> noArguments{};
                    uint64_t ignored = 0;
                    const auto status = win32FoundationInvokeGuestBlock(
                        frame, pendingBlock, noArguments, 0, ignored);
                    frame.generalPurpose[0] = status
                        ? 4 : 1;  // kCFRunLoopRunHandledSource / Finished
                    return core::Status::ok();
                }
                if (sourceFound) {
                    if (sourceContext != 0) {
                        const auto* context = readableGuestBytes(
                            frame, sourceContext, 0x50);
                        if (context != nullptr) {
                            uint64_t info = 0;
                            uint64_t perform = 0;
                            std::memcpy(&info, context + 8, sizeof(info));
                            std::memcpy(&perform, context + 0x48,
                                        sizeof(perform));
                            if (perform != 0) {
                                std::array<uint64_t, 8> arguments{};
                                arguments[0] = info;
                                uint64_t ignored = 0;
                                (void)win32FoundationInvokeGuestFunction(
                                    perform, arguments, 1, ignored);
                            }
                        }
                    }
                    frame.generalPurpose[0] = 4;  // kCFRunLoopRunHandledSource
                    return core::Status::ok();
                }
                frame.generalPurpose[0] = 1;  // kCFRunLoopRunFinished
                return core::Status::ok();
            }
            if (symbol == "CFRunLoopRun") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "CFRunLoopStop") {
                std::lock_guard lock(state().mutex);
                state().runLoopStopRequested = true;
                return core::Status::ok();
            }
            if (symbol == "CFRunLoopWakeUp") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "CFRunLoopPerformBlock") {
                const uint64_t runLoopToken = frame.generalPurpose[0];
                const uint64_t block = frame.generalPurpose[2];
                if (block == 0) return core::Status::ok();
                std::lock_guard lock(state().mutex);
                const uint64_t target = runLoopToken == 0
                    ? state().ensureRunLoop() : runLoopToken;
                auto found = state().objects.find(target);
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::RunLoop) {
                    found->second.pendingBlocks.push_back(block);
                }
                return core::Status::ok();
            }
            if (symbol == "CFRunLoopAddSource") {
                const uint64_t runLoopToken = frame.generalPurpose[0];
                const uint64_t sourceToken = frame.generalPurpose[1];
                if (sourceToken == 0) return core::Status::ok();
                std::lock_guard lock(state().mutex);
                const uint64_t target = runLoopToken == 0
                    ? state().ensureRunLoop() : runLoopToken;
                auto found = state().objects.find(target);
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::RunLoop) {
                    auto& sources = found->second.sources;
                    if (std::find(sources.begin(), sources.end(), sourceToken) ==
                        sources.end()) {
                        sources.push_back(sourceToken);
                        retainObjectLocked(state(), sourceToken);
                    }
                }
                return core::Status::ok();
            }
            if (symbol == "CFRunLoopRemoveSource") {
                const uint64_t runLoopToken = frame.generalPurpose[0];
                const uint64_t sourceToken = frame.generalPurpose[1];
                std::lock_guard lock(state().mutex);
                const uint64_t target = runLoopToken == 0
                    ? state().ensureRunLoop() : runLoopToken;
                auto found = state().objects.find(target);
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::RunLoop) {
                    auto& sources = found->second.sources;
                    const size_t previousSize = sources.size();
                    sources.erase(
                        std::remove(sources.begin(), sources.end(), sourceToken),
                        sources.end());
                    if (sources.size() != previousSize) {
                        releaseObjectLocked(state(), sourceToken);
                    }
                }
                return core::Status::ok();
            }
            if (symbol == "CFRunLoopSourceCreate") {
                const uint64_t context = frame.generalPurpose[2];
                const int64_t order = static_cast<int64_t>(frame.generalPurpose[1]);
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] =
                    state().createRunLoopSource(context, order);
                return core::Status::ok();
            }
            if (symbol == "CFRunLoopSourceInvalidate") {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[0]);
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::RunLoopSource) {
                    found->second.invalidated = true;
                }
                return core::Status::ok();
            }
            if (symbol == "CFRunLoopSourceSignal") {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[0]);
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::RunLoopSource) {
                    found->second.signaled = true;
                }
                return core::Status::ok();
            }
            if (symbol == "CFRunLoopAddObserver") {
                const uint64_t runLoopToken = frame.generalPurpose[0];
                const uint64_t observerToken = frame.generalPurpose[1];
                if (observerToken == 0) return core::Status::ok();
                std::lock_guard lock(state().mutex);
                const uint64_t target = runLoopToken == 0
                    ? state().ensureRunLoop() : runLoopToken;
                auto found = state().objects.find(target);
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::RunLoop) {
                    auto& observers = found->second.observers;
                    if (std::find(observers.begin(), observers.end(),
                                  observerToken) == observers.end()) {
                        observers.push_back(observerToken);
                        retainObjectLocked(state(), observerToken);
                    }
                }
                return core::Status::ok();
            }
            if (symbol == "CFRunLoopRemoveObserver") {
                const uint64_t runLoopToken = frame.generalPurpose[0];
                const uint64_t observerToken = frame.generalPurpose[1];
                std::lock_guard lock(state().mutex);
                const uint64_t target = runLoopToken == 0
                    ? state().ensureRunLoop() : runLoopToken;
                auto found = state().objects.find(target);
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::RunLoop) {
                    auto& observers = found->second.observers;
                    const size_t previousSize = observers.size();
                    observers.erase(
                        std::remove(observers.begin(), observers.end(),
                                    observerToken),
                        observers.end());
                    if (observers.size() != previousSize) {
                        releaseObjectLocked(state(), observerToken);
                    }
                }
                return core::Status::ok();
            }
            if (symbol == "CFRunLoopObserverCreateWithHandler") {
                const uint64_t activities = frame.generalPurpose[1];
                const bool repeats = (frame.generalPurpose[2] & 1U) != 0;
                const int64_t order = static_cast<int64_t>(frame.generalPurpose[3]);
                const uint64_t block = frame.generalPurpose[4];
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] = state().createRunLoopObserver(
                    activities, repeats, order, block, 0, 0);
                return core::Status::ok();
            }
            if (symbol == "CFRunLoopObserverCreate") {
                const uint64_t activities = frame.generalPurpose[1];
                const bool repeats = (frame.generalPurpose[2] & 1U) != 0;
                const int64_t order = static_cast<int64_t>(frame.generalPurpose[3]);
                const uint64_t callout = frame.generalPurpose[4];
                const uint64_t context = frame.generalPurpose[5];
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] = state().createRunLoopObserver(
                    activities, repeats, order, 0, callout, context);
                return core::Status::ok();
            }
            if (symbol == "CFRunLoopObserverInvalidate") {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[0]);
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::RunLoopObserver) {
                    found->second.invalidated = true;
                }
                return core::Status::ok();
            }
            if (symbol == "CFPreferencesCopyAppValue") {
                const std::string key = preferenceComponent(
                    frame, frame.generalPurpose[0], "");
                if (key.empty()) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const std::string application = preferenceComponent(
                    frame, frame.generalPurpose[1],
                    "kCFPreferencesCurrentApplication");
                const std::string composite = preferenceCompositeKey(
                    application, "kCFPreferencesCurrentUser",
                    "kCFPreferencesCurrentHost", key);
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] =
                    copyPreferenceValueLocked(state(), composite);
                return core::Status::ok();
            }
            if (symbol == "CFPreferencesCopyValue") {
                const std::string key = preferenceComponent(
                    frame, frame.generalPurpose[0], "");
                if (key.empty()) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const std::string application = preferenceComponent(
                    frame, frame.generalPurpose[1],
                    "kCFPreferencesCurrentApplication");
                const std::string user = preferenceComponent(
                    frame, frame.generalPurpose[2],
                    "kCFPreferencesCurrentUser");
                const std::string host = preferenceComponent(
                    frame, frame.generalPurpose[3],
                    "kCFPreferencesCurrentHost");
                const std::string composite = preferenceCompositeKey(
                    application, user, host, key);
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] =
                    copyPreferenceValueLocked(state(), composite);
                return core::Status::ok();
            }
            if (symbol == "CFPreferencesSetValue") {
                const std::string key = preferenceComponent(
                    frame, frame.generalPurpose[0], "");
                if (key.empty()) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const std::string application = preferenceComponent(
                    frame, frame.generalPurpose[2],
                    "kCFPreferencesCurrentApplication");
                const std::string user = preferenceComponent(
                    frame, frame.generalPurpose[3],
                    "kCFPreferencesCurrentUser");
                const std::string host = preferenceComponent(
                    frame, frame.generalPurpose[4],
                    "kCFPreferencesCurrentHost");
                const std::string composite = preferenceCompositeKey(
                    application, user, host, key);
                std::lock_guard lock(state().mutex);
                setPreferenceValueLocked(state(), composite,
                                         frame.generalPurpose[1]);
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "CFPreferencesSynchronize" ||
                symbol == "CFPreferencesAppSynchronize") {
                frame.generalPurpose[0] = 1;
                return core::Status::ok();
            }
            if (symbol == "CFPreferencesCopyKeyList") {
                const std::string application = preferenceComponent(
                    frame, frame.generalPurpose[0],
                    "kCFPreferencesCurrentApplication");
                const std::string user = preferenceComponent(
                    frame, frame.generalPurpose[1],
                    "kCFPreferencesCurrentUser");
                const std::string host = preferenceComponent(
                    frame, frame.generalPurpose[2],
                    "kCFPreferencesCurrentHost");
                std::string prefix = preferenceCompositeKey(
                    application, user, host, std::string());
                std::lock_guard lock(state().mutex);
                std::vector<uint64_t> keys;
                for (const auto& entry : state().preferences) {
                    if (entry.first.size() < prefix.size() ||
                        entry.first.compare(0, prefix.size(), prefix) != 0) {
                        continue;
                    }
                    const std::string key =
                        entry.first.substr(prefix.size());
                    const uint64_t keyObject = state().createString(key, true);
                    if (keyObject != 0) keys.push_back(keyObject);
                }
                frame.generalPurpose[0] = state().createArray(std::move(keys));
                return core::Status::ok();
            }
            if (symbol == "CFPreferencesGetAppBooleanValue" ||
                symbol == "CFPreferencesGetAppIntegerValue") {
                const bool wantsBoolean =
                    symbol == "CFPreferencesGetAppBooleanValue";
                const std::string key = preferenceComponent(
                    frame, frame.generalPurpose[0], "");
                const std::string application = preferenceComponent(
                    frame, frame.generalPurpose[1],
                    "kCFPreferencesCurrentApplication");
                bool exists = false;
                bool booleanResult = false;
                int64_t integerResult = 0;
                if (!key.empty()) {
                    const std::string composite = preferenceCompositeKey(
                        application, "kCFPreferencesCurrentUser",
                        "kCFPreferencesCurrentHost", key);
                    std::lock_guard lock(state().mutex);
                    const auto foundPreference =
                        state().preferences.find(composite);
                    if (foundPreference != state().preferences.end()) {
                        const auto foundObject =
                            state().objects.find(foundPreference->second);
                        if (foundObject != state().objects.end()) {
                            const Object& object = foundObject->second;
                            if (object.kind == ObjectKind::Boolean) {
                                exists = true;
                                booleanResult = object.booleanValue;
                                integerResult = object.booleanValue ? 1 : 0;
                            } else if (object.kind == ObjectKind::Number) {
                                exists = true;
                                integerResult = object.numberValue;
                                booleanResult = object.numberIsFloat
                                    ? object.doubleValue != 0.0
                                    : object.numberValue != 0;
                            } else if (object.kind == ObjectKind::String) {
                                exists = true;
                                booleanResult = object.text == "true" ||
                                    object.text == "TRUE" ||
                                    object.text == "yes" ||
                                    object.text == "YES" ||
                                    object.text == "1";
                                integerResult = static_cast<int64_t>(
                                    std::strtoll(object.text.c_str(), nullptr, 10));
                            }
                        }
                    }
                }
                if (frame.generalPurpose[2] != 0) {
                    auto* out = writableGuestBytes(
                        frame, frame.generalPurpose[2], sizeof(uint8_t));
                    if (out == nullptr) {
                        return core::Status::error(
                            core::StatusCode::InvalidFormat,
                            "CFPreferences boolean flag destination is unmapped");
                    }
                    *out = exists ? 1 : 0;
                }
                frame.generalPurpose[0] = wantsBoolean
                    ? (booleanResult ? 1 : 0)
                    : static_cast<uint64_t>(integerResult);
                return core::Status::ok();
            }
            if (symbol == "CFStringCreateMutable") {
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] = state().createString("");
                return core::Status::ok();
            }
            if (symbol == "CFStringGetCStringPtr") {
                const uint64_t stringAddress = frame.generalPurpose[0];
                {
                    std::lock_guard lock(state().mutex);
                    const auto found = state().objects.find(stringAddress);
                    if (found != state().objects.end() &&
                        found->second.kind == ObjectKind::String) {
                        frame.generalPurpose[0] =
                            ensureStringCStringLocked(found->second);
                        return core::Status::ok();
                    }
                }
                std::string text;
                if (!stringValue(frame, stringAddress, text)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                frame.generalPurpose[0] = allocateHostGuestMemory(
                    text.c_str(), text.size() + 1U, false);
                return core::Status::ok();
            }
            if (symbol == "CFStringGetCharacters") {
                std::string text;
                if (!stringValue(frame, frame.generalPurpose[0], text)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const int64_t location =
                    static_cast<int64_t>(frame.generalPurpose[1]);
                const int64_t length =
                    static_cast<int64_t>(frame.generalPurpose[2]);
                if (location < 0 || length <= 0) return core::Status::ok();
                const std::u16string units = utf16FromUtf8(text);
                if (static_cast<uint64_t>(location) >= units.size()) {
                    return core::Status::ok();
                }
                const size_t available = units.size() -
                    static_cast<size_t>(location);
                const size_t count = std::min<size_t>(
                    available, static_cast<size_t>(length));
                if (count == 0) return core::Status::ok();
                auto* destination = writableGuestBytes(
                    frame, frame.generalPurpose[3],
                    count * sizeof(char16_t));
                if (destination == nullptr) {
                    return core::Status::error(
                        core::StatusCode::InvalidFormat,
                        "CFStringGetCharacters destination is unmapped");
                }
                std::memcpy(destination,
                            units.data() + static_cast<size_t>(location),
                            count * sizeof(char16_t));
                return core::Status::ok();
            }
            if (symbol == "CFStringGetCharactersPtr") {
                const uint64_t stringAddress = frame.generalPurpose[0];
                {
                    std::lock_guard lock(state().mutex);
                    const auto found = state().objects.find(stringAddress);
                    if (found != state().objects.end() &&
                        found->second.kind == ObjectKind::String) {
                        frame.generalPurpose[0] =
                            ensureStringUtf16Locked(found->second);
                        return core::Status::ok();
                    }
                }
                std::string text;
                if (!stringValue(frame, stringAddress, text)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const std::u16string units = utf16FromUtf8(text);
                const size_t byteLength = units.size() * sizeof(char16_t);
                frame.generalPurpose[0] = allocateHostGuestMemory(
                    byteLength == 0 ? nullptr : units.data(), byteLength,
                    false);
                return core::Status::ok();
            }
            if (symbol == "CFStringGetCharacterAtIndex") {
                std::string text;
                if (!stringValue(frame, frame.generalPurpose[0], text)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const int64_t index =
                    static_cast<int64_t>(frame.generalPurpose[1]);
                const std::u16string units = utf16FromUtf8(text);
                frame.generalPurpose[0] = index >= 0 &&
                    static_cast<uint64_t>(index) < units.size()
                    ? static_cast<uint64_t>(units[static_cast<size_t>(index)])
                    : 0;
                return core::Status::ok();
            }
            if (symbol == "CFStringCreateWithBytes") {
                const int64_t signedLength =
                    static_cast<int64_t>(frame.generalPurpose[2]);
                if (signedLength < 0 ||
                    static_cast<uint64_t>(signedLength) > (1ULL << 26)) {
                    return core::Status::error(
                        core::StatusCode::InvalidArgument,
                        "CFStringCreateWithBytes length is outside the supported range");
                }
                std::string text;
                const size_t length = static_cast<size_t>(signedLength);
                if (length != 0) {
                    if (frame.generalPurpose[1] == 0) {
                        return core::Status::error(
                            core::StatusCode::InvalidArgument,
                            "CFStringCreateWithBytes bytes are null for a non-empty string");
                    }
                    const auto* bytes = readableGuestBytes(
                        frame, frame.generalPurpose[1], length);
                    if (bytes == nullptr) {
                        return core::Status::error(
                            core::StatusCode::InvalidFormat,
                            "CFStringCreateWithBytes bytes are unmapped");
                    }
                    text = decodeBytesToUtf8(
                        bytes, length,
                        static_cast<uint32_t>(frame.generalPurpose[3]));
                }
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] =
                    state().createString(std::move(text));
                return core::Status::ok();
            }
            if (symbol == "CFStringCreateWithFileSystemRepresentation") {
                std::string path;
                const auto status = readGuestCString(
                    frame, frame.generalPurpose[1], path,
                    "CFString file-system representation");
                if (!status) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] =
                    state().createString(std::move(path));
                return core::Status::ok();
            }
            if (symbol == "CFStringCreateWithSubstring") {
                std::string text;
                if (!stringValue(frame, frame.generalPurpose[1], text)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const int64_t location =
                    static_cast<int64_t>(frame.generalPurpose[2]);
                const int64_t length =
                    static_cast<int64_t>(frame.generalPurpose[3]);
                const std::u16string units = utf16FromUtf8(text);
                if (location < 0 || length < 0 ||
                    static_cast<uint64_t>(location) > units.size() ||
                    static_cast<uint64_t>(length) >
                        units.size() - static_cast<size_t>(location)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const std::u16string slice = units.substr(
                    static_cast<size_t>(location),
                    static_cast<size_t>(length));
                const std::string result = utf8FromUtf16(slice);
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] =
                    state().createString(result);
                return core::Status::ok();
            }
            if (symbol == "CFStringAppendCharacters") {
                const int64_t count =
                    static_cast<int64_t>(frame.generalPurpose[2]);
                if (count <= 0) return core::Status::ok();
                if (static_cast<uint64_t>(count) > (1ULL << 22) ||
                    frame.generalPurpose[1] == 0) {
                    return core::Status::error(
                        core::StatusCode::InvalidArgument,
                        "CFStringAppendCharacters range is outside the supported range");
                }
                const auto* source = readableGuestBytes(
                    frame, frame.generalPurpose[1],
                    static_cast<size_t>(count) * sizeof(char16_t));
                if (source == nullptr) {
                    return core::Status::error(
                        core::StatusCode::InvalidFormat,
                        "CFStringAppendCharacters characters are unmapped");
                }
                std::u16string units(static_cast<size_t>(count), u'\0');
                std::memcpy(units.data(), source,
                            static_cast<size_t>(count) * sizeof(char16_t));
                const std::string suffix = utf8FromUtf16(units);
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[0]);
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::String) {
                    assignStringTextLocked(found->second,
                                           found->second.text + suffix);
                }
                return core::Status::ok();
            }
            if (symbol == "CFStringDelete") {
                const int64_t location =
                    static_cast<int64_t>(frame.generalPurpose[1]);
                const int64_t length =
                    static_cast<int64_t>(frame.generalPurpose[2]);
                if (location < 0 || length <= 0) return core::Status::ok();
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[0]);
                if (found == state().objects.end() ||
                    found->second.kind != ObjectKind::String) {
                    return core::Status::ok();
                }
                std::u16string units = utf16FromUtf8(found->second.text);
                if (static_cast<uint64_t>(location) >= units.size()) {
                    return core::Status::ok();
                }
                const size_t start = static_cast<size_t>(location);
                const size_t count = std::min<size_t>(
                    static_cast<size_t>(length), units.size() - start);
                units.erase(start, count);
                assignStringTextLocked(found->second, utf8FromUtf16(units));
                return core::Status::ok();
            }
            if (symbol == "CFStringLowercase") {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[0]);
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::String) {
                    std::string lowered = found->second.text;
                    for (char& ch : lowered) {
                        const unsigned char byte =
                            static_cast<unsigned char>(ch);
                        if (byte < 0x80) {
                            ch = static_cast<char>(
                                std::tolower(static_cast<int>(byte)));
                        }
                    }
                    assignStringTextLocked(found->second, std::move(lowered));
                }
                return core::Status::ok();
            }
            if (symbol == "CFStringFold") {
                const uint64_t flags = frame.generalPurpose[1];
                if ((flags & 1U) == 0) return core::Status::ok();
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[0]);
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::String) {
                    std::string folded = found->second.text;
                    for (char& ch : folded) {
                        const unsigned char byte =
                            static_cast<unsigned char>(ch);
                        if (byte < 0x80) {
                            ch = static_cast<char>(
                                std::tolower(static_cast<int>(byte)));
                        }
                    }
                    assignStringTextLocked(found->second, std::move(folded));
                }
                return core::Status::ok();
            }
            if (symbol == "CFStringNormalize") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "CFStringConvertEncodingToNSStringEncoding") {
                frame.generalPurpose[0] = nsStringEncodingFromCF(
                    static_cast<uint32_t>(frame.generalPurpose[0]));
                return core::Status::ok();
            }
            if (symbol == "CFStringConvertNSStringEncodingToEncoding") {
                frame.generalPurpose[0] = cfStringEncodingFromNS(
                    frame.generalPurpose[0]);
                return core::Status::ok();
            }
            if (symbol == "CFStringGetNameOfEncoding") {
                const char* name = cfStringEncodingName(
                    static_cast<uint32_t>(frame.generalPurpose[0]));
                if (name == nullptr) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] = state().createString(name, true);
                return core::Status::ok();
            }
            if (symbol == "CFStringCreateWithFormat") {
                std::string format;
                if (!stringValue(frame, frame.generalPurpose[2], format)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                std::string result;
                result.reserve(format.size() + 16U);
                size_t gpIndex = 3;
                size_t fpIndex = 0;
                const auto nextGeneral = [&]() -> uint64_t {
                    if (gpIndex < frame.generalPurpose.size()) {
                        return frame.generalPurpose[gpIndex++];
                    }
                    ++gpIndex;
                    return 0;
                };
                for (size_t index = 0; index < format.size(); ++index) {
                    const char ch = format[index];
                    if (ch != '%') {
                        result.push_back(ch);
                        continue;
                    }
                    if (index + 1 >= format.size()) {
                        result.push_back('%');
                        break;
                    }
                    ++index;
                    if (format[index] == '%') {
                        result.push_back('%');
                        continue;
                    }
                    std::string specification = "%";
                    while (index < format.size() &&
                           (format[index] == '-' || format[index] == '+' ||
                            format[index] == ' ' || format[index] == '#' ||
                            format[index] == '0')) {
                        specification.push_back(format[index++]);
                    }
                    if (index < format.size() && format[index] == '*') {
                        specification.append(std::to_string(static_cast<int>(
                            static_cast<int64_t>(nextGeneral()))));
                        ++index;
                    } else {
                        while (index < format.size() &&
                               format[index] >= '0' && format[index] <= '9') {
                            specification.push_back(format[index++]);
                        }
                    }
                    if (index < format.size() && format[index] == '.') {
                        specification.push_back(format[index++]);
                        if (index < format.size() && format[index] == '*') {
                            specification.append(std::to_string(static_cast<int>(
                                static_cast<int64_t>(nextGeneral()))));
                            ++index;
                        } else {
                            while (index < format.size() &&
                                   format[index] >= '0' &&
                                   format[index] <= '9') {
                                specification.push_back(format[index++]);
                            }
                        }
                    }
                    while (index < format.size() &&
                           (format[index] == 'h' || format[index] == 'l' ||
                            format[index] == 'q' || format[index] == 'z' ||
                            format[index] == 't' || format[index] == 'j' ||
                            format[index] == 'L')) {
                        ++index;
                    }
                    if (index >= format.size()) break;
                    const char conversion = format[index];
                    if (conversion == '@') {
                        const uint64_t object = nextGeneral();
                        std::string text;
                        if (object != 0 &&
                            stringValue(frame, object, text)) {
                            result += text;
                        } else {
                            result += "(null)";
                        }
                    } else if (conversion == 's') {
                        const uint64_t pointer = nextGeneral();
                        std::string text;
                        const auto status = readGuestCString(
                            frame, pointer, text,
                            "CFString format argument");
                        if (status) result += text;
                        else result += "(null)";
                    } else if (conversion == 'c') {
                        const int value =
                            static_cast<int>(nextGeneral() & 0xFFU);
                        result.push_back(static_cast<char>(value));
                    } else if (conversion == 'd' || conversion == 'i' ||
                               conversion == 'u' || conversion == 'o' ||
                               conversion == 'x' || conversion == 'X') {
                        const uint64_t value = nextGeneral();
                        const std::string conversionSpec =
                            specification + "ll" + conversion;
                        char buffer[128]{};
                        int written = 0;
                        if (conversion == 'd' || conversion == 'i') {
                            written = std::snprintf(
                                buffer, sizeof(buffer),
                                conversionSpec.c_str(),
                                static_cast<long long>(value));
                        } else {
                            written = std::snprintf(
                                buffer, sizeof(buffer),
                                conversionSpec.c_str(),
                                static_cast<unsigned long long>(value));
                        }
                        if (written > 0) result.append(buffer);
                    } else if (conversion == 'f' || conversion == 'F' ||
                               conversion == 'e' || conversion == 'E' ||
                               conversion == 'g' || conversion == 'G' ||
                               conversion == 'a' || conversion == 'A') {
                        double value = 0.0;
                        if (fpIndex < frame.vectors.size()) {
                            std::memcpy(&value,
                                        &frame.vectors[fpIndex][0],
                                        sizeof(value));
                            ++fpIndex;
                        }
                        const std::string conversionSpec =
                            specification + conversion;
                        char buffer[128]{};
                        const int written = std::snprintf(
                            buffer, sizeof(buffer), conversionSpec.c_str(),
                            value);
                        if (written > 0) result.append(buffer);
                    } else if (conversion == 'p') {
                        const uint64_t value = nextGeneral();
                        const std::string conversionSpec =
                            specification + "p";
                        char buffer[128]{};
                        const int written = std::snprintf(
                            buffer, sizeof(buffer), conversionSpec.c_str(),
                            reinterpret_cast<void*>(
                                static_cast<uintptr_t>(value)));
                        if (written > 0) result.append(buffer);
                    } else if (conversion == 'n') {
                        (void)nextGeneral();
                    } else {
                        result.push_back('%');
                        result.push_back(conversion);
                    }
                }
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] =
                    state().createString(std::move(result));
                return core::Status::ok();
            }
            if (symbol == "CFArrayCreateMutable") {
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] = state().createArray({});
                return core::Status::ok();
            }
            if (symbol == "CFArrayAppendValue") {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[0]);
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::Array) {
                    found->second.values.push_back(frame.generalPurpose[1]);
                }
                return core::Status::ok();
            }
            if (symbol == "CFArrayAppendArray") {
                const uint64_t arrayAddress = frame.generalPurpose[0];
                const uint64_t otherAddress = frame.generalPurpose[1];
                const int64_t location =
                    static_cast<int64_t>(frame.generalPurpose[2]);
                const int64_t length =
                    static_cast<int64_t>(frame.generalPurpose[3]);
                if (location < 0 || length < 0) return core::Status::ok();
                std::lock_guard lock(state().mutex);
                const auto target = state().objects.find(arrayAddress);
                const auto other = state().objects.find(otherAddress);
                if (target == state().objects.end() ||
                    target->second.kind != ObjectKind::Array ||
                    other == state().objects.end() ||
                    other->second.kind != ObjectKind::Array) {
                    return core::Status::ok();
                }
                const size_t start = std::min<size_t>(
                    static_cast<size_t>(location), other->second.values.size());
                const size_t count = std::min<size_t>(
                    static_cast<size_t>(length),
                    other->second.values.size() - start);
                std::vector<uint64_t> additions(
                    other->second.values.begin() + static_cast<ptrdiff_t>(start),
                    other->second.values.begin() +
                        static_cast<ptrdiff_t>(start + count));
                target->second.values.insert(target->second.values.end(),
                                             additions.begin(),
                                             additions.end());
                return core::Status::ok();
            }
            if (symbol == "CFArrayRemoveValueAtIndex") {
                const uint64_t index = frame.generalPurpose[1];
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[0]);
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::Array &&
                    index < found->second.values.size()) {
                    auto& values = found->second.values;
                    values.erase(values.begin() +
                                 static_cast<ptrdiff_t>(index));
                }
                return core::Status::ok();
            }
            if (symbol == "CFArraySortValues") {
                const uint64_t arrayAddress = frame.generalPurpose[0];
                const int64_t location =
                    static_cast<int64_t>(frame.generalPurpose[1]);
                const int64_t length =
                    static_cast<int64_t>(frame.generalPurpose[2]);
                const uint64_t comparator = frame.generalPurpose[3];
                const uint64_t context = frame.generalPurpose[4];
                if (length <= 1 || comparator == 0 || location < 0) {
                    return core::Status::ok();
                }
                std::vector<uint64_t> slice;
                size_t start = 0;
                size_t originalSize = 0;
                {
                    std::lock_guard lock(state().mutex);
                    const auto found = state().objects.find(arrayAddress);
                    if (found == state().objects.end() ||
                        found->second.kind != ObjectKind::Array) {
                        return core::Status::ok();
                    }
                    start = std::min<size_t>(
                        static_cast<size_t>(location),
                        found->second.values.size());
                    originalSize = found->second.values.size();
                    const size_t count = std::min<size_t>(
                        static_cast<size_t>(length),
                        found->second.values.size() - start);
                    slice.assign(
                        found->second.values.begin() +
                            static_cast<ptrdiff_t>(start),
                        found->second.values.begin() +
                            static_cast<ptrdiff_t>(start + count));
                }
                if (slice.size() < 2) return core::Status::ok();
                std::vector<uint64_t> sorted;
                sorted.reserve(slice.size());
                bool failed = false;
                for (const uint64_t value : slice) {
                    size_t position = sorted.size();
                    while (position > 0) {
                        std::array<uint64_t, 8> arguments{};
                        arguments[0] = sorted[position - 1];
                        arguments[1] = value;
                        arguments[2] = context;
                        uint64_t comparison = 0;
                        const auto status = win32FoundationInvokeGuestFunction(
                            comparator, arguments, 3, comparison);
                        if (!status) {
                            failed = true;
                            break;
                        }
                        if (static_cast<int32_t>(comparison) <= 0) break;
                        --position;
                    }
                    if (failed) break;
                    sorted.insert(sorted.begin() +
                                      static_cast<ptrdiff_t>(position),
                                  value);
                }
                if (failed) return core::Status::ok();
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(arrayAddress);
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::Array &&
                    found->second.values.size() == originalSize &&
                    start + sorted.size() <= found->second.values.size()) {
                    std::copy(sorted.begin(), sorted.end(),
                              found->second.values.begin() +
                                  static_cast<ptrdiff_t>(start));
                }
                return core::Status::ok();
            }
            if (symbol == "CFArrayBSearchValues") {
                const uint64_t arrayAddress = frame.generalPurpose[0];
                const int64_t location =
                    static_cast<int64_t>(frame.generalPurpose[1]);
                const int64_t length =
                    static_cast<int64_t>(frame.generalPurpose[2]);
                const uint64_t value = frame.generalPurpose[3];
                const uint64_t comparator = frame.generalPurpose[4];
                const uint64_t context = frame.generalPurpose[5];
                if (comparator == 0 || location < 0 || length <= 0) {
                    frame.generalPurpose[0] = static_cast<uint64_t>(-1);
                    return core::Status::ok();
                }
                std::vector<uint64_t> slice;
                size_t start = 0;
                {
                    std::lock_guard lock(state().mutex);
                    const auto found = state().objects.find(arrayAddress);
                    if (found == state().objects.end() ||
                        found->second.kind != ObjectKind::Array) {
                        frame.generalPurpose[0] = static_cast<uint64_t>(-1);
                        return core::Status::ok();
                    }
                    start = std::min<size_t>(
                        static_cast<size_t>(location),
                        found->second.values.size());
                    const size_t count = std::min<size_t>(
                        static_cast<size_t>(length),
                        found->second.values.size() - start);
                    slice.assign(
                        found->second.values.begin() +
                            static_cast<ptrdiff_t>(start),
                        found->second.values.begin() +
                            static_cast<ptrdiff_t>(start + count));
                }
                size_t low = 0;
                size_t high = slice.size();
                while (low < high) {
                    const size_t middle = low + (high - low) / 2;
                    std::array<uint64_t, 8> arguments{};
                    arguments[0] = value;
                    arguments[1] = slice[middle];
                    arguments[2] = context;
                    uint64_t comparison = 0;
                    const auto status = win32FoundationInvokeGuestFunction(
                        comparator, arguments, 3, comparison);
                    if (!status) {
                        frame.generalPurpose[0] = static_cast<uint64_t>(-1);
                        return core::Status::ok();
                    }
                    const int32_t signedComparison =
                        static_cast<int32_t>(comparison);
                    if (signedComparison < 0) {
                        high = middle;
                    } else if (signedComparison > 0) {
                        low = middle + 1;
                    } else {
                        frame.generalPurpose[0] =
                            static_cast<uint64_t>(start + middle);
                        return core::Status::ok();
                    }
                }
                frame.generalPurpose[0] = static_cast<uint64_t>(-1);
                return core::Status::ok();
            }
            if (symbol == "CFDictionaryCreateMutableCopy") {
                const uint64_t otherAddress = frame.generalPurpose[2];
                std::vector<std::pair<uint64_t, uint64_t>> entries;
                {
                    std::lock_guard lock(state().mutex);
                    const auto other = state().objects.find(otherAddress);
                    if (other != state().objects.end() &&
                        other->second.kind == ObjectKind::Dictionary) {
                        entries = other->second.entries;
                    }
                }
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] =
                    state().createDictionary(std::move(entries));
                return core::Status::ok();
            }
            if (symbol == "CFDictionaryRemoveValue") {
                const uint64_t key = frame.generalPurpose[1];
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[0]);
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::Dictionary) {
                    auto& entries = found->second.entries;
                    const auto existing = std::find_if(
                        entries.begin(), entries.end(), [&](const auto& entry) {
                            return dictionaryKeysEqualLocked(state(), entry.first,
                                                             key);
                        });
                    if (existing != entries.end()) entries.erase(existing);
                }
                return core::Status::ok();
            }
            if (symbol == "CFDictionaryRemoveAllValues") {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[0]);
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::Dictionary) {
                    found->second.entries.clear();
                }
                return core::Status::ok();
            }
            if (symbol == "CFDictionaryGetCount") {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[0]);
                frame.generalPurpose[0] =
                    found != state().objects.end() &&
                            found->second.kind == ObjectKind::Dictionary
                        ? found->second.entries.size() : 0;
                return core::Status::ok();
            }
            if (symbol == "CFDictionaryGetValueIfPresent") {
                const uint64_t dictionary = frame.generalPurpose[0];
                const uint64_t key = frame.generalPurpose[1];
                uint64_t result = 0;
                bool foundValue = false;
                {
                    std::lock_guard lock(state().mutex);
                    const auto found = state().objects.find(dictionary);
                    if (found != state().objects.end() &&
                        found->second.kind == ObjectKind::Dictionary) {
                        const auto existing = std::find_if(
                            found->second.entries.begin(),
                            found->second.entries.end(),
                            [&](const auto& entry) {
                                return dictionaryKeysEqualLocked(state(),
                                                                 entry.first,
                                                                 key);
                            });
                        if (existing != found->second.entries.end()) {
                            result = existing->second;
                            foundValue = true;
                        }
                    }
                }
                if (!foundValue &&
                    win32FoundationObjectCategory(dictionary) ==
                        Win32FoundationObjectCategory::Dictionary) {
                    std::string keyText;
                    if (stringValue(frame, key, keyText)) {
                        foundValue = win32FoundationDictionaryTextValue(
                            dictionary, keyText, result);
                    }
                }
                if (foundValue && frame.generalPurpose[2] != 0) {
                    auto* destination = writableGuestBytes(
                        frame, frame.generalPurpose[2], sizeof(uint64_t));
                    if (destination == nullptr) {
                        return core::Status::error(
                            core::StatusCode::InvalidFormat,
                            "CFDictionaryGetValueIfPresent destination is unmapped");
                    }
                    std::memcpy(destination, &result, sizeof(result));
                }
                frame.generalPurpose[0] = foundValue ? 1 : 0;
                return core::Status::ok();
            }
            if (symbol == "CFDictionaryApplyFunction") {
                const uint64_t applier = frame.generalPurpose[1];
                const uint64_t context = frame.generalPurpose[2];
                if (applier == 0) return core::Status::ok();
                std::vector<std::pair<uint64_t, uint64_t>> entries;
                {
                    std::lock_guard lock(state().mutex);
                    const auto found = state().objects.find(frame.generalPurpose[0]);
                    if (found != state().objects.end() &&
                        found->second.kind == ObjectKind::Dictionary) {
                        entries = found->second.entries;
                    }
                }
                for (const auto& entry : entries) {
                    std::array<uint64_t, 8> arguments{};
                    arguments[0] = entry.first;
                    arguments[1] = entry.second;
                    arguments[2] = context;
                    uint64_t ignored = 0;
                    const auto status = win32FoundationInvokeGuestFunction(
                        applier, arguments, 3, ignored);
                    if (!status) break;
                }
                return core::Status::ok();
            }
            if (symbol == "CFSetGetTypeID") {
                frame.generalPurpose[0] = kSetTypeId;
                return core::Status::ok();
            }
            if (symbol == "CFSetCreateMutable") {
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] = state().createSet();
                return core::Status::ok();
            }
            if (symbol == "CFSetAddValue") {
                const uint64_t candidate = frame.generalPurpose[1];
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[0]);
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::Set) {
                    auto& values = found->second.values;
                    const bool present = std::any_of(
                        values.begin(), values.end(), [&](uint64_t existing) {
                            return objectValuesEqualLocked(state(), existing,
                                                           candidate);
                        });
                    if (!present) values.push_back(candidate);
                }
                return core::Status::ok();
            }
            if (symbol == "CFSetRemoveValue") {
                const uint64_t candidate = frame.generalPurpose[1];
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[0]);
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::Set) {
                    auto& values = found->second.values;
                    const auto existing = std::find_if(
                        values.begin(), values.end(), [&](uint64_t value) {
                            return objectValuesEqualLocked(state(), value,
                                                           candidate);
                        });
                    if (existing != values.end()) values.erase(existing);
                }
                return core::Status::ok();
            }
            if (symbol == "CFSetRemoveAllValues") {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[0]);
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::Set) {
                    found->second.values.clear();
                }
                return core::Status::ok();
            }
            if (symbol == "CFSetContainsValue") {
                const uint64_t candidate = frame.generalPurpose[1];
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[0]);
                bool present = false;
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::Set) {
                    present = std::any_of(
                        found->second.values.begin(),
                        found->second.values.end(), [&](uint64_t value) {
                            return objectValuesEqualLocked(state(), value,
                                                           candidate);
                        });
                }
                frame.generalPurpose[0] = present ? 1 : 0;
                return core::Status::ok();
            }
            if (symbol == "CFSetGetValueIfPresent") {
                const uint64_t candidate = frame.generalPurpose[1];
                bool present = false;
                uint64_t result = 0;
                {
                    std::lock_guard lock(state().mutex);
                    const auto found = state().objects.find(frame.generalPurpose[0]);
                    if (found != state().objects.end() &&
                        found->second.kind == ObjectKind::Set) {
                        const auto existing = std::find_if(
                            found->second.values.begin(),
                            found->second.values.end(), [&](uint64_t value) {
                                return objectValuesEqualLocked(state(), value,
                                                               candidate);
                            });
                        if (existing != found->second.values.end()) {
                            result = *existing;
                            present = true;
                        }
                    }
                }
                if (present && frame.generalPurpose[2] != 0) {
                    auto* destination = writableGuestBytes(
                        frame, frame.generalPurpose[2], sizeof(uint64_t));
                    if (destination == nullptr) {
                        return core::Status::error(
                            core::StatusCode::InvalidFormat,
                            "CFSetGetValueIfPresent destination is unmapped");
                    }
                    std::memcpy(destination, &result, sizeof(result));
                }
                frame.generalPurpose[0] = present ? 1 : 0;
                return core::Status::ok();
            }
            if (symbol == "CFSetGetCount") {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[0]);
                frame.generalPurpose[0] =
                    found != state().objects.end() &&
                            found->second.kind == ObjectKind::Set
                        ? found->second.values.size() : 0;
                return core::Status::ok();
            }
            if (symbol == "CFSetGetValues") {
                std::vector<uint64_t> values;
                {
                    std::lock_guard lock(state().mutex);
                    const auto found = state().objects.find(frame.generalPurpose[0]);
                    if (found != state().objects.end() &&
                        found->second.kind == ObjectKind::Set) {
                        values = found->second.values;
                    }
                }
                if (!values.empty()) {
                    if (frame.generalPurpose[1] == 0) {
                        return core::Status::error(
                            core::StatusCode::InvalidArgument,
                            "CFSetGetValues destination is null");
                    }
                    const size_t byteCount = values.size() * sizeof(uint64_t);
                    auto* destination = writableGuestBytes(
                        frame, frame.generalPurpose[1], byteCount);
                    if (destination == nullptr) {
                        return core::Status::error(
                            core::StatusCode::InvalidFormat,
                            "CFSetGetValues destination is unmapped");
                    }
                    std::memcpy(destination, values.data(), byteCount);
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "CFDataGetTypeID") {
                frame.generalPurpose[0] = kDataTypeId;
                return core::Status::ok();
            }
            if (symbol == "CFDataCreate") {
                const int64_t signedLength =
                    static_cast<int64_t>(frame.generalPurpose[2]);
                if (signedLength < 0 ||
                    static_cast<uint64_t>(signedLength) > (1ULL << 30)) {
                    return core::Status::error(
                        core::StatusCode::InvalidArgument,
                        "CFDataCreate length is outside the supported range");
                }
                std::vector<uint8_t> data;
                if (signedLength != 0) {
                    if (frame.generalPurpose[1] == 0) {
                        return core::Status::error(
                            core::StatusCode::InvalidArgument,
                            "CFDataCreate bytes are null for non-empty data");
                    }
                    const auto* source = readableGuestBytes(
                        frame, frame.generalPurpose[1],
                        static_cast<size_t>(signedLength));
                    if (source == nullptr) {
                        return core::Status::error(
                            core::StatusCode::InvalidFormat,
                            "CFDataCreate bytes are unmapped");
                    }
                    data.assign(source,
                                source + static_cast<size_t>(signedLength));
                }
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] = state().createData(std::move(data));
                return core::Status::ok();
            }
            if (symbol == "CFDataCreateMutable") {
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] = state().createData({});
                return core::Status::ok();
            }
            if (symbol == "CFDataGetLength") {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[0]);
                frame.generalPurpose[0] =
                    found != state().objects.end() &&
                            found->second.kind == ObjectKind::Data
                        ? found->second.bytes.size() : 0;
                return core::Status::ok();
            }
            if (symbol == "CFDataGetBytePtr") {
                uint64_t result = 0;
                {
                    std::lock_guard lock(state().mutex);
                    const auto found = state().objects.find(frame.generalPurpose[0]);
                    if (found != state().objects.end() &&
                        found->second.kind == ObjectKind::Data) {
                        Object& object = found->second;
                        if (object.byteBuffer == 0 ||
                            object.byteCapacity < object.bytes.size()) {
                            const uint64_t address = allocateHostGuestMemory(
                                object.bytes.empty() ? nullptr
                                                     : object.bytes.data(),
                                object.bytes.size(), true);
                            if (address != 0) {
                                object.byteBuffer = address;
                                object.byteCapacity =
                                    std::max<size_t>(1U, object.bytes.size());
                            }
                        }
                        result = object.byteBuffer;
                    }
                }
                frame.generalPurpose[0] = result;
                return core::Status::ok();
            }
            if (symbol == "CFDataGetBytes") {
                const int64_t location =
                    static_cast<int64_t>(frame.generalPurpose[1]);
                const int64_t length =
                    static_cast<int64_t>(frame.generalPurpose[2]);
                if (location < 0 || length <= 0) return core::Status::ok();
                std::vector<uint8_t> snapshot;
                {
                    std::lock_guard lock(state().mutex);
                    const auto found = state().objects.find(frame.generalPurpose[0]);
                    if (found == state().objects.end() ||
                        found->second.kind != ObjectKind::Data) {
                        return core::Status::ok();
                    }
                    const auto& bytes = found->second.bytes;
                    if (static_cast<uint64_t>(location) >= bytes.size()) {
                        return core::Status::ok();
                    }
                    const size_t start = static_cast<size_t>(location);
                    const size_t count = std::min<size_t>(
                        static_cast<size_t>(length), bytes.size() - start);
                    snapshot.assign(bytes.begin() + static_cast<ptrdiff_t>(start),
                                    bytes.begin() +
                                        static_cast<ptrdiff_t>(start + count));
                }
                if (snapshot.empty()) return core::Status::ok();
                if (frame.generalPurpose[3] == 0) {
                    return core::Status::error(
                        core::StatusCode::InvalidArgument,
                        "CFDataGetBytes destination is null");
                }
                auto* destination = writableGuestBytes(
                    frame, frame.generalPurpose[3], snapshot.size());
                if (destination == nullptr) {
                    return core::Status::error(
                        core::StatusCode::InvalidFormat,
                        "CFDataGetBytes destination is unmapped");
                }
                std::memcpy(destination, snapshot.data(), snapshot.size());
                return core::Status::ok();
            }
            if (symbol == "CFDataAppendBytes") {
                const int64_t signedLength =
                    static_cast<int64_t>(frame.generalPurpose[2]);
                if (signedLength < 0 ||
                    static_cast<uint64_t>(signedLength) > (1ULL << 30)) {
                    return core::Status::error(
                        core::StatusCode::InvalidArgument,
                        "CFDataAppendBytes length is outside the supported range");
                }
                std::vector<uint8_t> appended;
                if (signedLength != 0) {
                    if (frame.generalPurpose[1] == 0) {
                        return core::Status::error(
                            core::StatusCode::InvalidArgument,
                            "CFDataAppendBytes bytes are null for non-empty data");
                    }
                    const auto* source = readableGuestBytes(
                        frame, frame.generalPurpose[1],
                        static_cast<size_t>(signedLength));
                    if (source == nullptr) {
                        return core::Status::error(
                            core::StatusCode::InvalidFormat,
                            "CFDataAppendBytes bytes are unmapped");
                    }
                    appended.assign(
                        source, source + static_cast<size_t>(signedLength));
                }
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[0]);
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::Data) {
                    Object& object = found->second;
                    object.bytes.insert(object.bytes.end(), appended.begin(),
                                        appended.end());
                    object.byteBuffer = 0;
                    object.byteCapacity = 0;
                }
                return core::Status::ok();
            }
            if (symbol == "CFDataReplaceBytes") {
                const int64_t location =
                    static_cast<int64_t>(frame.generalPurpose[1]);
                const int64_t removeLength =
                    static_cast<int64_t>(frame.generalPurpose[2]);
                const int64_t newLength =
                    static_cast<int64_t>(frame.generalPurpose[4]);
                if (location < 0 || removeLength < 0 || newLength < 0 ||
                    static_cast<uint64_t>(newLength) > (1ULL << 30)) {
                    return core::Status::error(
                        core::StatusCode::InvalidArgument,
                        "CFDataReplaceBytes range is outside the supported range");
                }
                std::vector<uint8_t> replacement;
                if (newLength != 0) {
                    if (frame.generalPurpose[3] == 0) {
                        return core::Status::error(
                            core::StatusCode::InvalidArgument,
                            "CFDataReplaceBytes bytes are null for non-empty data");
                    }
                    const auto* source = readableGuestBytes(
                        frame, frame.generalPurpose[3],
                        static_cast<size_t>(newLength));
                    if (source == nullptr) {
                        return core::Status::error(
                            core::StatusCode::InvalidFormat,
                            "CFDataReplaceBytes bytes are unmapped");
                    }
                    replacement.assign(
                        source, source + static_cast<size_t>(newLength));
                }
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[0]);
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::Data) {
                    Object& object = found->second;
                    auto& bytes = object.bytes;
                    const size_t start = std::min<size_t>(
                        static_cast<size_t>(location), bytes.size());
                    const size_t remove = std::min<size_t>(
                        bytes.size() - start,
                        static_cast<size_t>(removeLength));
                    bytes.erase(bytes.begin() + static_cast<ptrdiff_t>(start),
                                bytes.begin() +
                                    static_cast<ptrdiff_t>(start + remove));
                    bytes.insert(
                        bytes.begin() + static_cast<ptrdiff_t>(start),
                        replacement.begin(), replacement.end());
                    object.byteBuffer = 0;
                    object.byteCapacity = 0;
                }
                return core::Status::ok();
            }
            if (symbol == "CFDataSetLength") {
                const int64_t newLength =
                    static_cast<int64_t>(frame.generalPurpose[1]);
                if (newLength < 0 ||
                    static_cast<uint64_t>(newLength) > (1ULL << 30)) {
                    return core::Status::error(
                        core::StatusCode::InvalidArgument,
                        "CFDataSetLength length is outside the supported range");
                }
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[0]);
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::Data) {
                    found->second.bytes.resize(
                        static_cast<size_t>(newLength), 0);
                    found->second.byteBuffer = 0;
                    found->second.byteCapacity = 0;
                }
                return core::Status::ok();
            }
            if (symbol == "CFNumberGetTypeID") {
                frame.generalPurpose[0] = kNumberTypeId;
                return core::Status::ok();
            }
            if (symbol == "CFNumberCreate") {
                const int type = static_cast<int>(frame.generalPurpose[1]);
                const uint64_t valueAddress = frame.generalPurpose[2];
                if (valueAddress == 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                size_t size = 0;
                const bool isFloat = type == 5 || type == 6 || type == 12 ||
                                     type == 13 || type == 16;
                if (type == 1 || type == 7) size = 1;
                else if (type == 2 || type == 8) size = 2;
                else if (type == 3 || type == 9 || type == 12 || type == 5) size = 4;
                else if (type == 4 || type == 10 || type == 11 || type == 14 ||
                         type == 15 || type == 16 || type == 6 || type == 13) size = 8;
                if (size == 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const auto* source =
                    readableGuestBytes(frame, valueAddress, size);
                if (source == nullptr) {
                    return core::Status::error(
                        core::StatusCode::InvalidFormat,
                        "CFNumberCreate value is unmapped");
                }
                int64_t integerValue = 0;
                double doubleValue = 0.0;
                if (isFloat) {
                    if (size == 4) {
                        float value = 0.0f;
                        std::memcpy(&value, source, sizeof(value));
                        doubleValue = static_cast<double>(value);
                    } else {
                        double value = 0.0;
                        std::memcpy(&value, source, sizeof(value));
                        doubleValue = value;
                    }
                    integerValue = static_cast<int64_t>(doubleValue);
                } else {
                    if (size == 1) {
                        int8_t value = 0;
                        std::memcpy(&value, source, sizeof(value));
                        integerValue = value;
                    } else if (size == 2) {
                        int16_t value = 0;
                        std::memcpy(&value, source, sizeof(value));
                        integerValue = value;
                    } else if (size == 4) {
                        int32_t value = 0;
                        std::memcpy(&value, source, sizeof(value));
                        integerValue = value;
                    } else {
                        int64_t value = 0;
                        std::memcpy(&value, source, sizeof(value));
                        integerValue = value;
                    }
                    doubleValue = static_cast<double>(integerValue);
                }
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] = state().createNumberTyped(
                    integerValue, doubleValue, isFloat, type);
                return core::Status::ok();
            }
            if (symbol == "CFNumberGetType") {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[0]);
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::Number) {
                    frame.generalPurpose[0] = found->second.numberType != 0
                        ? static_cast<uint64_t>(found->second.numberType)
                        : static_cast<uint64_t>(4);
                } else {
                    frame.generalPurpose[0] = 0;
                }
                return core::Status::ok();
            }
            if (symbol == "CFNumberIsFloatType") {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[0]);
                frame.generalPurpose[0] =
                    found != state().objects.end() &&
                            found->second.kind == ObjectKind::Number &&
                            found->second.numberIsFloat
                        ? 1 : 0;
                return core::Status::ok();
            }
            if (symbol == "CFDateGetTypeID") {
                frame.generalPurpose[0] = kDateTypeId;
                return core::Status::ok();
            }
            if (symbol == "CFDateCreate") {
                double at = 0.0;
                std::memcpy(&at, &frame.vectors[0][0], sizeof(at));
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] = state().createDate(at);
                return core::Status::ok();
            }
            if (symbol == "CFDateGetAbsoluteTime") {
                double at = 0.0;
                {
                    std::lock_guard lock(state().mutex);
                    const auto found = state().objects.find(frame.generalPurpose[0]);
                    if (found != state().objects.end() &&
                        found->second.kind == ObjectKind::Date) {
                        at = found->second.doubleValue;
                    }
                }
                std::memcpy(&frame.vectors[0][0], &at, sizeof(at));
                frame.vectors[0][1] = 0;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "CFDateCompare") {
                uint64_t comparison = 0;
                {
                    std::lock_guard lock(state().mutex);
                    const auto left =
                        state().objects.find(frame.generalPurpose[0]);
                    const auto right =
                        state().objects.find(frame.generalPurpose[1]);
                    if (left != state().objects.end() &&
                        right != state().objects.end() &&
                        left->second.kind == ObjectKind::Date &&
                        right->second.kind == ObjectKind::Date) {
                        const double lhs = left->second.doubleValue;
                        const double rhs = right->second.doubleValue;
                        comparison = lhs < rhs
                            ? static_cast<uint64_t>(-1)
                            : (lhs > rhs ? 1 : 0);
                    }
                }
                frame.generalPurpose[0] = comparison;
                return core::Status::ok();
            }
            if (symbol == "CFEqual") {
                const uint64_t lhs = frame.generalPurpose[0];
                const uint64_t rhs = frame.generalPurpose[1];
                bool equal = false;
                if (lhs != 0 && rhs != 0) {
                    std::lock_guard lock(state().mutex);
                    equal = objectValuesEqualLocked(state(), lhs, rhs);
                }
                if (!equal && lhs != 0 && rhs != 0) {
                    std::string leftText;
                    std::string rightText;
                    if (stringValue(frame, lhs, leftText) &&
                        stringValue(frame, rhs, rightText)) {
                        equal = leftText == rightText;
                    }
                }
                frame.generalPurpose[0] = equal ? 1 : 0;
                return core::Status::ok();
            }
            if (symbol == "CFHash") {
                const uint64_t address = frame.generalPurpose[0];
                bool known = false;
                uint64_t hash = 0;
                {
                    std::lock_guard lock(state().mutex);
                    known = state().objects.find(address) !=
                            state().objects.end();
                    if (known) {
                        hash = hashCoreFoundationObjectLocked(state(), address);
                    }
                }
                if (!known) {
                    std::string text;
                    if (stringValue(frame, address, text)) {
                        hash = hashBytes(1469598103934665603ULL,
                                         text.data(), text.size());
                    } else {
                        hash = hashBytes(1469598103934665603ULL,
                                         &address, sizeof(address));
                    }
                }
                frame.generalPurpose[0] = hash == 0 ? 1 : hash;
                return core::Status::ok();
            }
            if (symbol == "CFAllocatorGetDefault") {
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] = state().ensureDefaultAllocator();
                return core::Status::ok();
            }
            if (symbol == "CFAllocatorAllocate") {
                const uint64_t size = frame.generalPurpose[1];
                if (size == 0 || size > (1ULL << 30)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                frame.generalPurpose[0] = allocateHostGuestMemory(
                    nullptr, static_cast<size_t>(size), true);
                return core::Status::ok();
            }
            if (symbol == "CFAllocatorDeallocate") {
                // Host-readable ranges cannot be unregistered, so allocator
                // blocks are intentionally retained for process lifetime.
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "CFLocaleGetTypeID") {
                frame.generalPurpose[0] = kLocaleTypeId;
                return core::Status::ok();
            }
            if (symbol == "CFLocaleCopyCurrent") {
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] = state().createLocale("en_US");
                return core::Status::ok();
            }
            if (symbol == "CFLocaleCreate") {
                std::string identifier = "en_US";
                if (frame.generalPurpose[1] != 0) {
                    std::string text;
                    if (stringValue(frame, frame.generalPurpose[1], text) &&
                        !text.empty()) {
                        identifier = std::move(text);
                    }
                }
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] =
                    state().createLocale(std::move(identifier));
                return core::Status::ok();
            }
            if (symbol == "CFLocaleGetIdentifier") {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[0]);
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::Locale) {
                    frame.generalPurpose[0] =
                        state().createString(found->second.text);
                } else {
                    frame.generalPurpose[0] = 0;
                }
                return core::Status::ok();
            }
            if (symbol == "CFUUIDGetTypeID") {
                frame.generalPurpose[0] = kUUIDTypeId;
                return core::Status::ok();
            }
            if (symbol == "CFUUIDCreate") {
                std::lock_guard lock(state().mutex);
                static uint64_t uuidCounter = 0;
                std::vector<uint8_t> bytes(16, 0);
                uint64_t seed = static_cast<uint64_t>(
                    std::chrono::high_resolution_clock::now()
                        .time_since_epoch().count()) ^
                    (++uuidCounter * 0x9e3779b97f4a7c15ULL) ^
                    reinterpret_cast<uint64_t>(&bytes);
                const auto nextRandom = [&seed]() -> uint64_t {
                    seed += 0x9e3779b97f4a7c15ULL;
                    uint64_t value = seed;
                    value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ULL;
                    value = (value ^ (value >> 27)) * 0x94d049bb133111ebULL;
                    return value ^ (value >> 31);
                };
                const uint64_t first = nextRandom();
                const uint64_t second = nextRandom();
                for (size_t index = 0; index < 8; ++index) {
                    bytes[index] =
                        static_cast<uint8_t>(first >> (index * 8));
                    bytes[8 + index] =
                        static_cast<uint8_t>(second >> (index * 8));
                }
                bytes[6] = static_cast<uint8_t>((bytes[6] & 0x0F) | 0x40);
                bytes[8] = static_cast<uint8_t>((bytes[8] & 0x3F) | 0x80);
                frame.generalPurpose[0] =
                    state().createUUID(std::move(bytes));
                return core::Status::ok();
            }
            if (symbol == "CFUUIDCreateFromString") {
                std::string text;
                std::vector<uint8_t> bytes;
                if (!stringValue(frame, frame.generalPurpose[1], text) ||
                    !parseUuidString(text, bytes)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] =
                    state().createUUID(std::move(bytes));
                return core::Status::ok();
            }
            if (symbol == "CFUUIDCreateFromUUIDBytes") {
                std::array<uint8_t, 16> bytes{};
                const uint64_t first = frame.generalPurpose[1];
                const uint64_t second = frame.generalPurpose[2];
                std::memcpy(bytes.data(), &first, sizeof(first));
                std::memcpy(bytes.data() + 8, &second, sizeof(second));
                std::vector<uint8_t> data(bytes.begin(), bytes.end());
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] =
                    state().createUUID(std::move(data));
                return core::Status::ok();
            }
            if (symbol == "CFUUIDCreateString" ||
                symbol == "CFUUIDCopyString") {
                const auto found = [&]() {
                    std::lock_guard lock(state().mutex);
                    const auto object =
                        state().objects.find(frame.generalPurpose[1]);
                    if (object == state().objects.end() ||
                        object->second.kind != ObjectKind::UUID) {
                        return static_cast<uint64_t>(0);
                    }
                    return state().createString(
                        formatUuidString(object->second.bytes));
                }();
                frame.generalPurpose[0] = found;
                return core::Status::ok();
            }
            if (symbol == "CFUUIDGetUUIDBytes") {
                std::array<uint8_t, 16> bytes{};
                {
                    std::lock_guard lock(state().mutex);
                    const auto found =
                        state().objects.find(frame.generalPurpose[0]);
                    if (found != state().objects.end() &&
                        found->second.kind == ObjectKind::UUID) {
                        const size_t count = std::min<size_t>(
                            found->second.bytes.size(), bytes.size());
                        std::memcpy(bytes.data(),
                                    found->second.bytes.data(), count);
                    }
                }
                uint64_t first = 0;
                uint64_t second = 0;
                std::memcpy(&first, bytes.data(), sizeof(first));
                std::memcpy(&second, bytes.data() + 8, sizeof(second));
                frame.generalPurpose[0] = first;
                frame.generalPurpose[1] = second;
                return core::Status::ok();
            }
            if (symbol == "CFCharacterSetGetTypeID") {
                frame.generalPurpose[0] = kCharacterSetTypeId;
                return core::Status::ok();
            }
            if (symbol == "CFCharacterSetGetPredefined") {
                const int64_t predefined =
                    static_cast<int64_t>(frame.generalPurpose[0]);
                if (predefined <= 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                std::lock_guard lock(state().mutex);
                if (predefined <
                    static_cast<int64_t>(
                        state().predefinedCharacterSets.size())) {
                    auto& slot =
                        state().predefinedCharacterSets[
                            static_cast<size_t>(predefined)];
                    if (slot == 0) {
                        slot = state().createCharacterSet(predefined, true);
                    }
                    frame.generalPurpose[0] = slot;
                } else {
                    frame.generalPurpose[0] =
                        state().createCharacterSet(predefined, true);
                }
                return core::Status::ok();
            }
            if (symbol == "CFCharacterSetIsCharacterMember") {
                const uint16_t character =
                    static_cast<uint16_t>(frame.generalPurpose[1]);
                bool member = false;
                {
                    std::lock_guard lock(state().mutex);
                    const auto found =
                        state().objects.find(frame.generalPurpose[0]);
                    if (found != state().objects.end() &&
                        found->second.kind == ObjectKind::CharacterSet) {
                        member = characterSetContains(
                            found->second.numberValue, character);
                    }
                }
                frame.generalPurpose[0] = member ? 1 : 0;
                return core::Status::ok();
            }
            if (symbol == "CFStringTokenizerGetTypeID") {
                frame.generalPurpose[0] = kStringTokenizerTypeId;
                return core::Status::ok();
            }
            if (symbol == "CFStringTokenizerCreate") {
                std::string text;
                if (!stringValue(frame, frame.generalPurpose[1], text)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const std::u16string units = utf16FromUtf8(text);
                const int64_t signedStart =
                    static_cast<int64_t>(frame.generalPurpose[2]);
                const int64_t signedLength =
                    static_cast<int64_t>(frame.generalPurpose[3]);
                const size_t start = signedStart < 0 ? 0
                    : std::min<size_t>(static_cast<size_t>(signedStart),
                                       units.size());
                size_t end = start;
                if (signedLength < 0) {
                    end = units.size();
                } else if (signedLength > 0) {
                    end = std::min<size_t>(
                        units.size(),
                        start + std::min<size_t>(
                            static_cast<size_t>(signedLength),
                            units.size() - start));
                }
                std::vector<std::pair<uint64_t, uint64_t>> ranges;
                size_t index = start;
                while (index < end) {
                    while (index < end && tokenSeparator(units[index])) {
                        ++index;
                    }
                    if (index >= end) break;
                    const size_t tokenStart = index;
                    while (index < end && !tokenSeparator(units[index])) {
                        ++index;
                    }
                    ranges.emplace_back(
                        static_cast<uint64_t>(tokenStart),
                        static_cast<uint64_t>(index - tokenStart));
                }
                std::lock_guard lock(state().mutex);
                const uint64_t tokenizer =
                    state().createStringTokenizer(std::move(text));
                if (tokenizer != 0) {
                    auto found = state().objects.find(tokenizer);
                    if (found != state().objects.end()) {
                        found->second.entries = std::move(ranges);
                        found->second.numberValue = -1;
                    }
                }
                frame.generalPurpose[0] = tokenizer;
                return core::Status::ok();
            }
            if (symbol == "CFStringTokenizerAdvanceToNextToken") {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[0]);
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::StringTokenizer) {
                    const int64_t next = found->second.numberValue + 1;
                    if (next >= 0 &&
                        static_cast<size_t>(next) <
                            found->second.entries.size()) {
                        found->second.numberValue = next;
                        frame.generalPurpose[0] = 1;
                        return core::Status::ok();
                    }
                    found->second.numberValue =
                        static_cast<int64_t>(found->second.entries.size());
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "CFStringTokenizerGetCurrentTokenRange") {
                uint64_t location = 0;
                uint64_t length = 0;
                {
                    std::lock_guard lock(state().mutex);
                    const auto found =
                        state().objects.find(frame.generalPurpose[0]);
                    if (found != state().objects.end() &&
                        found->second.kind == ObjectKind::StringTokenizer &&
                        found->second.numberValue >= 0 &&
                        static_cast<size_t>(found->second.numberValue) <
                            found->second.entries.size()) {
                        const auto& range = found->second.entries[
                            static_cast<size_t>(found->second.numberValue)];
                        location = range.first;
                        length = range.second;
                    }
                }
                frame.generalPurpose[0] = location;
                frame.generalPurpose[1] = length;
                return core::Status::ok();
            }
            if (symbol == "CFStringTokenizerGoToTokenAtIndex") {
                const int64_t target =
                    static_cast<int64_t>(frame.generalPurpose[1]);
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[0]);
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::StringTokenizer) {
                    int64_t matched = -1;
                    for (size_t index = 0;
                         index < found->second.entries.size(); ++index) {
                        const auto& range = found->second.entries[index];
                        const int64_t start =
                            static_cast<int64_t>(range.first);
                        const int64_t length =
                            static_cast<int64_t>(range.second);
                        if (target >= start && target < start + length) {
                            matched = static_cast<int64_t>(index);
                            break;
                        }
                    }
                    if (matched >= 0) {
                        found->second.numberValue = matched;
                        frame.generalPurpose[0] = 1;
                        return core::Status::ok();
                    }
                    found->second.numberValue =
                        static_cast<int64_t>(found->second.entries.size());
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            return core::Status::error(core::StatusCode::Unsupported,
                                       "unsupported translated CoreFoundation call: " + symbol);
        }, guestAddress);
}

}  // namespace
core::Status win32CoreFoundationSetApplicationContext(
    std::string_view bundlePath, std::string_view executablePath,
    std::string_view bundleIdentifier) {
    if (bundlePath.empty() || executablePath.empty()) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "CoreFoundation application context requires bundle and executable paths");
    }
    std::lock_guard lock(state().mutex);
    state().bundlePath =
        normalizeCoreFoundationPath(std::filesystem::path(bundlePath).generic_string());
    state().executablePath =
        normalizeCoreFoundationPath(std::filesystem::path(executablePath).generic_string());
    state().mainBundle = state().createBundle(state().bundlePath, true);
    state().bundleIdentifier = state().createString(std::string(bundleIdentifier), true);
    if (state().mainBundle == 0 || state().bundleIdentifier == 0) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "CoreFoundation guest arena cannot store application context");
    }
    return core::Status::ok();
}
uint64_t win32CoreFoundationCreateString(std::string_view text, bool immortal) {
    std::lock_guard lock(state().mutex);
    return state().createString(std::string(text), immortal);
}
uint64_t win32CoreFoundationCreateArray(std::span<const uint64_t> values) {
    std::lock_guard lock(state().mutex);
    return state().createArray(std::vector<uint64_t>(values.begin(), values.end()));
}
uint64_t win32CoreFoundationCreateBoolean(bool value) {
    std::lock_guard lock(state().mutex);
    return state().createBoolean(value);
}
uint64_t win32CoreFoundationCreateNumber(int64_t value) {
    std::lock_guard lock(state().mutex);
    return state().createNumber(value);
}
uint64_t win32CoreFoundationCreateDictionary(
    std::span<const std::pair<uint64_t, uint64_t>> entries) {
    std::lock_guard lock(state().mutex);
    return state().createDictionary(
        std::vector<std::pair<uint64_t, uint64_t>>(entries.begin(), entries.end()));
}
uint64_t win32CoreFoundationCreateURL(std::string_view path, bool immortal) {
    std::lock_guard lock(state().mutex);
    return state().createURL(std::string(path), immortal);
}
uint64_t win32CoreFoundationRunLoopToken() {
    auto& value = state();
    std::lock_guard lock(value.mutex);
    return value.ensureRunLoop();
}

uint64_t win32CoreFoundationCreateOpaque() {
    std::lock_guard lock(state().mutex);
    return state().createOpaque();
}
bool win32CoreFoundationStringValue(
    const exec::AArch64GuestServiceCallFrame& frame,
    uint64_t address, std::string& out) {
    return stringValue(frame, address, out);
}
bool win32CoreFoundationURLValue(
    const exec::AArch64GuestServiceCallFrame&,
    uint64_t address, std::string& out) {
    return objectText(address, ObjectKind::URL, out);
}
bool win32CoreFoundationCFStringValue(uint64_t address, std::string& out) {
    std::lock_guard lock(state().mutex);
    const auto found = state().objects.find(address);
    if (found == state().objects.end() ||
        found->second.kind != ObjectKind::String) {
        return false;
    }
    out = found->second.text;
    return true;
}
bool win32CoreFoundationArrayValues(uint64_t address,
                                    std::vector<uint64_t>& out) {
    std::lock_guard lock(state().mutex);
    const auto found = state().objects.find(address);
    if (found == state().objects.end() ||
        found->second.kind != ObjectKind::Array) {
        return false;
    }
    out = found->second.values;
    return true;
}
bool win32CoreFoundationSetValues(uint64_t address,
                                  std::vector<uint64_t>& out) {
    std::lock_guard lock(state().mutex);
    const auto found = state().objects.find(address);
    if (found == state().objects.end() ||
        found->second.kind != ObjectKind::Set) {
        return false;
    }
    out = found->second.values;
    return true;
}
bool win32CoreFoundationDictionaryEntries(
    uint64_t address, std::vector<std::pair<uint64_t, uint64_t>>& out) {
    std::lock_guard lock(state().mutex);
    const auto found = state().objects.find(address);
    if (found == state().objects.end() ||
        found->second.kind != ObjectKind::Dictionary) {
        return false;
    }
    out = found->second.entries;
    return true;
}
bool win32CoreFoundationDataValue(uint64_t address, std::string& out) {
    std::lock_guard lock(state().mutex);
    const auto found = state().objects.find(address);
    if (found == state().objects.end() ||
        found->second.kind != ObjectKind::Data) {
        return false;
    }
    out.assign(reinterpret_cast<const char*>(found->second.bytes.data()),
               found->second.bytes.size());
    return true;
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
    const bool supported = symbol == "CFAbsoluteTimeGetCurrent" ||
        symbol == "CFBundleGetMainBundle" || symbol == "CFBundleGetIdentifier" ||
        symbol == "CFBundleCreate" || symbol == "_CFBundleCreateUnique" ||
        symbol == "CFBundleCopyBuiltInPlugInsURL" ||
        symbol == "CFBundleCopyBundleURL" || symbol == "CFBundleCopyExecutableURL" ||
        symbol == "CFBundleCopyBundleURLForExecutableURL" ||
        symbol == "_CFBundleCopyBundleURLForExecutableURL" ||
        symbol == "CFBundleCopyResourcesDirectoryURL" ||
        symbol == "CFURLCopyAbsoluteURL" || symbol == "CFURLCreateFromFileSystemRepresentation" ||
        symbol == "CFURLCreateWithFileSystemPath" || symbol == "CFURLCreateWithString" ||
        symbol == "CFURLCopyFileSystemPath" || symbol == "CFURLGetString" ||
        symbol == "CFURLGetFileSystemRepresentation" ||
        symbol == "CFArrayCreate" || symbol == "CFArrayGetCount" ||
        symbol == "CFArrayGetValueAtIndex" || symbol == "CFArrayGetTypeID" ||
        symbol == "CFDictionaryCreateMutable" || symbol == "CFDictionaryAddValue" ||
        symbol == "CFDictionaryGetTypeID" || symbol == "CFDictionaryGetValue" ||
        symbol == "CFNumberGetValue" || symbol == "CFStringCompare" ||
        symbol == "CFBooleanGetTypeID" || symbol == "CFBooleanGetValue" ||
        symbol == "CFGetTypeID" || symbol == "CFLocaleCopyPreferredLanguages" ||
        symbol == "_CFGetProgname" || symbol == "_CFStringGetLength2" ||
        symbol == "_CFBundleCopyInfoPlistURL" ||
        symbol == "_CFBundleCreateFilteredInfoPlist" ||
        symbol == "_CFBundleCreateWithExecutableURLIfLooksLikeBundle" ||
        symbol == "_CFBundleFlushBundleCaches" ||
        symbol == "_CFCopySystemVersionDictionary" ||
        symbol == "_CFCopyServerVersionDictionary" ||
        symbol == "_CFRuntimeCreateInstance" ||
        symbol == "_CFRuntimeRegisterClass" ||
        symbol == "__CFRecordAllocationEvent" ||
        symbol == "CFErrorGetTypeID" || symbol == "CFErrorGetDomain" ||
        symbol == "CFErrorGetCode" || symbol == "CFErrorCopyUserInfo" ||
        symbol == "CFErrorCreate" ||
        symbol == "CFErrorCreateWithUserInfoKeysAndValues" ||
        symbol == "CFErrorCopyDescription" ||
        symbol == "CFErrorCopyFailureReason" ||
        symbol == "CFErrorCopyRecoverySuggestion";
    const bool supportedTail = symbol == "CFPreferencesCopyAppValue" ||
        symbol == "CFRelease" || symbol == "CFRetain" ||
        symbol == "CFStringGetCString" || symbol == "CFStringGetTypeID" ||
        symbol == "CFStringGetMaximumSizeOfFileSystemRepresentation" ||
        symbol == "CFStringGetFileSystemRepresentation";
    constexpr std::string_view kExpandedSymbols[] = {
        "CFRunLoopGetCurrent", "CFRunLoopGetMain", "CFRunLoopGetTypeID",
        "CFRunLoopSourceGetTypeID", "CFRunLoopObserverGetTypeID",
        "CFRunLoopRun", "CFRunLoopRunInMode", "CFRunLoopStop",
        "CFRunLoopWakeUp", "CFRunLoopPerformBlock", "CFRunLoopAddSource",
        "CFRunLoopRemoveSource", "CFRunLoopSourceCreate",
        "CFRunLoopSourceInvalidate", "CFRunLoopSourceSignal",
        "CFRunLoopAddObserver", "CFRunLoopRemoveObserver",
        "CFRunLoopObserverCreateWithHandler", "CFRunLoopObserverCreate",
        "CFRunLoopObserverInvalidate",
        "CFPreferencesCopyValue", "CFPreferencesSetValue",
        "CFPreferencesSynchronize", "CFPreferencesAppSynchronize",
        "CFPreferencesCopyKeyList", "CFPreferencesGetAppBooleanValue",
        "CFPreferencesGetAppIntegerValue",
        "CFStringGetLength", "CFStringGetCStringPtr",
        "CFStringGetCharacters", "CFStringGetCharactersPtr",
        "CFStringGetCharacterAtIndex", "CFStringCreateMutable",
        "CFStringCreateWithBytes",
        "CFStringCreateWithFileSystemRepresentation",
        "CFStringCreateWithSubstring", "CFStringAppendCharacters",
        "CFStringDelete", "CFStringLowercase", "CFStringFold",
        "CFStringNormalize", "CFStringConvertEncodingToNSStringEncoding",
        "CFStringConvertNSStringEncodingToEncoding",
        "CFStringGetNameOfEncoding", "CFStringCreateWithFormat",
        "CFArrayCreateMutable", "CFArrayAppendValue", "CFArrayAppendArray",
        "CFArrayRemoveValueAtIndex", "CFArraySortValues",
        "CFArrayBSearchValues",
        "CFDictionarySetValue", "CFDictionaryCreateMutableCopy",
        "CFDictionaryRemoveValue", "CFDictionaryRemoveAllValues",
        "CFDictionaryGetCount", "CFDictionaryGetValueIfPresent",
        "CFDictionaryApplyFunction",
        "CFSetGetTypeID", "CFSetCreateMutable", "CFSetAddValue",
        "CFSetRemoveValue", "CFSetRemoveAllValues", "CFSetContainsValue",
        "CFSetGetValueIfPresent", "CFSetGetCount", "CFSetGetValues",
        "CFDataGetTypeID", "CFDataCreate", "CFDataCreateMutable",
        "CFDataGetLength", "CFDataGetBytePtr", "CFDataGetBytes",
        "CFDataAppendBytes", "CFDataReplaceBytes", "CFDataSetLength",
        "CFNumberGetTypeID", "CFNumberCreate", "CFNumberGetType",
        "CFNumberIsFloatType",
        "CFDateGetTypeID", "CFDateCreate", "CFDateGetAbsoluteTime",
        "CFDateCompare",
        "CFEqual", "CFHash", "CFAllocatorGetDefault",
        "CFAllocatorAllocate", "CFAllocatorDeallocate",
        "CFLocaleGetTypeID", "CFLocaleCopyCurrent", "CFLocaleCreate",
        "CFLocaleGetIdentifier",
        "CFUUIDGetTypeID", "CFUUIDCreate", "CFUUIDCreateFromString",
        "CFUUIDCreateFromUUIDBytes", "CFUUIDCreateString",
        "CFUUIDCopyString", "CFUUIDGetUUIDBytes",
        "CFCharacterSetGetTypeID", "CFCharacterSetGetPredefined",
        "CFCharacterSetIsCharacterMember",
        "CFStringTokenizerGetTypeID", "CFStringTokenizerCreate",
        "CFStringTokenizerAdvanceToNextToken",
        "CFStringTokenizerGetCurrentTokenRange",
        "CFStringTokenizerGoToTokenAtIndex"};
    bool expandedSupported = false;
    for (const auto candidate : kExpandedSymbols) {
        if (symbol == candidate) {
            expandedSupported = true;
            break;
        }
    }
    if (!supported && !supportedTail && !expandedSupported) {
        // Strong CoreFoundation imports must be linkable before their first use.
        // Bind a fail-closed trampoline so unsupported APIs stop only when
        // actually executed, never by fabricating a return value during fixups.
        if (!symbol.starts_with("CF")) {
            handled = false;
            guestAddress = 0;
            return core::Status::ok();
        }
    }
    handled = true;
    return bindCall(symbolName, bridge, guestAddress);
}

}  // namespace mosaic::runtime::detail

#endif
