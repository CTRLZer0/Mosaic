// Mosaic — Foundation object runtime for translated Darwin guests on Win32.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32FoundationRuntime.h"

#if defined(_WIN32)

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <iterator>
#include <limits>
#include <mutex>
#include <new>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/objc/RuntimeBridge.h>
#include <mosaic/objc/WindowsHostRuntime.h>
#include <mosaic/platform/Environment.h>
#include <mosaic/process/ApplicationContainer.h>

#include "Win32ProviderBridge.h"
#include "Win32ProviderMemory.h"
namespace mosaic::runtime::detail {
namespace {

constexpr size_t kStringArenaSize = 128U * 1024U;
constexpr size_t kDataArenaSize = 512U * 1024U;

// Darwin arm64 uses 16 KiB pages. Guests size and align buffers with the
// Foundation page helpers, so report the platform page size even though the
// Win32 allocation granularity is smaller.
constexpr uint64_t kFoundationPageSize = 16U * 1024U;

enum class ObjectKind {
    String,
    Array,
    Dictionary,
    UserDefaults,
    ProcessInfo,
    Generic,
};

struct ObjectPayload {
    ObjectKind kind = ObjectKind::Generic;
    std::string text;
    uint64_t utf8Address = 0;
    std::vector<uint64_t> values;
    std::unordered_map<std::string, uint64_t> keyedValues;
};

struct MapTableState {
    std::vector<std::pair<uint64_t, uint64_t>> entries;
};

struct MapEnumeratorState {
    uint64_t table = 0;
    size_t index = 0;
};

struct State {
    std::mutex mutex;
    alignas(16) std::array<uint8_t, kStringArenaSize> stringArena{};
    size_t stringArenaOffset = 0;
    alignas(16) std::array<uint8_t, kDataArenaSize> dataArena{};
    size_t dataArenaOffset = 0;
    std::unordered_map<uint64_t, MapTableState> mapTables;
    std::unordered_map<uint64_t, MapEnumeratorState> mapEnumerators;
    uint64_t nextMapTableToken = 0x4d4150540001ULL;
    uint64_t nextMapEnumeratorToken = 0x4d4150450001ULL;
    uint64_t uncaughtExceptionHandler = 0;
    void* nsObjectClass = nullptr;
    void* nsStringClass = nullptr;
    void* nsArrayClass = nullptr;
    void* nsDictionaryClass = nullptr;
    void* nsUserDefaultsClass = nullptr;
    void* nsProcessInfoClass = nullptr;
    void* nsConstantStringClass = nullptr;
    uint64_t standardUserDefaults = 0;
    uint64_t processInfo = 0;
    uint64_t processEnvironment = 0;
    uint64_t processNameObject = 0;
    std::string processName = "mosaic";
    std::unordered_map<uint64_t, ObjectPayload> objects;
    std::unordered_map<std::string, uint64_t> defaultObjects;
    std::unordered_map<std::string, uint64_t> defaultScalars;
};

State& state() {
    static State value;
    return value;
}

std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}

core::Status ensureClasses() {
    auto& value = state();
    if (value.nsObjectClass != nullptr && value.nsStringClass != nullptr &&
        value.nsArrayClass != nullptr && value.nsDictionaryClass != nullptr &&
        value.nsUserDefaultsClass != nullptr && value.nsProcessInfoClass != nullptr &&
        value.nsConstantStringClass != nullptr)
        return core::Status::ok();

    auto status = objc::ensureWindowsHostClass(
        "NSObject", {}, value.nsObjectClass);
    if (!status) return status;
    // Guest __cfstring constants carry CFConstantStringClassReference in their
    // isa slot; the loader binds that data import to this host class. The
    // constant's text is read from the guest struct, not from an object map.
    status = objc::ensureWindowsHostClass(
        "NSConstantString", "NSObject", value.nsConstantStringClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSString", "NSObject", value.nsStringClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSArray", "NSObject", value.nsArrayClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSDictionary", "NSObject", value.nsDictionaryClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSUserDefaults", "NSObject", value.nsUserDefaultsClass);
    if (!status) return status;
    return objc::ensureWindowsHostClass(
        "NSProcessInfo", "NSObject", value.nsProcessInfoClass);
}

template <typename T>
bool readGuestScalar(const exec::AArch64GuestServiceCallFrame& frame,
                     uint64_t address, T& out) noexcept {
    const auto* bytes = readableGuestBytes(frame, address, sizeof(T));
    if (bytes == nullptr) return false;
    std::memcpy(&out, bytes, sizeof(T));
    return true;
}

uint64_t allocateUtf8Locked(State& value, std::string_view text) {
    const size_t size = text.size() + 1U;
    const size_t aligned = (value.stringArenaOffset + 7U) & ~size_t{7U};
    if (aligned > value.stringArena.size() ||
        size > value.stringArena.size() - aligned) return 0;

    auto* destination = value.stringArena.data() + aligned;
    if (!text.empty()) std::memcpy(destination, text.data(), text.size());
    destination[text.size()] = '\0';
    value.stringArenaOffset = aligned + size;
    return reinterpret_cast<uint64_t>(destination);
}

uint64_t createString(std::string text) {
    if (!ensureClasses()) return 0;
    void* object = objc::createWindowsHostObject(state().nsStringClass);
    if (object == nullptr) return 0;

    const uint64_t token = reinterpret_cast<uint64_t>(object);
    std::lock_guard lock(state().mutex);
    const uint64_t utf8 = allocateUtf8Locked(state(), text);
    if (utf8 == 0) return 0;

    state().objects.emplace(token, ObjectPayload{
        ObjectKind::String, std::move(text), utf8, {}});
    return token;
}uint64_t createArray(std::vector<uint64_t> values) {
    if (!ensureClasses()) return 0;
    void* object = objc::createWindowsHostObject(state().nsArrayClass);
    if (object == nullptr) return 0;

    const uint64_t token = reinterpret_cast<uint64_t>(object);
    std::lock_guard lock(state().mutex);
    ObjectPayload payload;
    payload.kind = ObjectKind::Array;
    payload.values = std::move(values);
    state().objects.emplace(token, std::move(payload));
    return token;
}

uint64_t createDictionary(std::unordered_map<std::string, uint64_t> values) {
    if (!ensureClasses()) return 0;
    void* object = objc::createWindowsHostObject(state().nsDictionaryClass);
    if (object == nullptr) return 0;

    const uint64_t token = reinterpret_cast<uint64_t>(object);
    std::lock_guard lock(state().mutex);
    ObjectPayload payload;
    payload.kind = ObjectKind::Dictionary;
    payload.keyedValues = std::move(values);
    state().objects.emplace(token, std::move(payload));
    return token;
}

std::optional<ObjectKind> classKind(uint64_t token) {
    if (!ensureClasses()) return std::nullopt;
    if (token == reinterpret_cast<uint64_t>(state().nsStringClass))
        return ObjectKind::String;
    if (token == reinterpret_cast<uint64_t>(state().nsArrayClass))
        return ObjectKind::Array;
    if (token == reinterpret_cast<uint64_t>(state().nsDictionaryClass))
        return ObjectKind::Dictionary;
    if (token == reinterpret_cast<uint64_t>(state().nsUserDefaultsClass))
        return ObjectKind::UserDefaults;
    if (token == reinterpret_cast<uint64_t>(state().nsProcessInfoClass))
        return ObjectKind::ProcessInfo;
    if (token == reinterpret_cast<uint64_t>(state().nsObjectClass))
        return ObjectKind::Generic;
    return std::nullopt;
}bool isGuestAbsolutePath(const char* value) {
    if (value == nullptr || value[0] != '/') return false;
    return std::strchr(value, '\\') == nullptr;
}

std::string guestHome() {
    if (const char* fixed = std::getenv("CFFIXED_USER_HOME");
        isGuestAbsolutePath(fixed)) return fixed;
    if (const char* home = std::getenv("HOME");
        isGuestAbsolutePath(home)) return home;
    return process::ApplicationContainerConfig{}.guestHome;
}

std::string userPath(uint64_t directory, bool expandTilde) {
    const std::string home = expandTilde ? guestHome() : "~";
    switch (directory) {
        case 5: return home + "/Library";
        case 7: return home;
        case 9: return home + "/Documents";
        case 12: return home + "/Desktop";
        case 13: return home + "/Library/Caches";
        case 14: return home + "/Library/Application Support";
        case 15: return home + "/Downloads";
        case 17: return home + "/Movies";
        case 18: return home + "/Music";
        case 19: return home + "/Pictures";
        case 21: return home + "/Public";
        case 22: return home + "/Library/PreferencePanes";
        case 23: return home + "/Library/Application Scripts";
        default: return {};
    }
}void appendDomainPath(std::vector<std::string>& paths,
                      uint64_t directory, uint64_t domain,
                      bool expandTilde) {
    if (domain == 1U) {
        auto path = userPath(directory, expandTilde);
        if (!path.empty()) paths.push_back(std::move(path));
        return;
    }
    if (domain == 2U) {
        if (directory == 1 || directory == 100) paths.emplace_back("/Applications");
        else if (directory == 5 || directory == 101) paths.emplace_back("/Library");
        return;
    }
    if (domain == 4U) {
        if (directory == 1 || directory == 100) paths.emplace_back("/Network/Applications");
        else if (directory == 5 || directory == 101) paths.emplace_back("/Network/Library");
        return;
    }
    if (domain == 8U) {
        if (directory == 1 || directory == 100) paths.emplace_back("/System/Applications");
        else if (directory == 5 || directory == 101) paths.emplace_back("/System/Library");
    }
}uint64_t makeSearchPaths(uint64_t directory, uint64_t domains,
                         bool expandTilde) {
    constexpr std::array<uint64_t, 4> kDomains{1U, 2U, 4U, 8U};
    std::vector<std::string> paths;
    for (const uint64_t domain : kDomains) {
        if ((domains & domain) != 0U)
            appendDomainPath(paths, directory, domain, expandTilde);
    }

    std::vector<uint64_t> strings;
    strings.reserve(paths.size());
    for (auto& path : paths) {
        const uint64_t string = createString(std::move(path));
        if (string == 0) return 0;
        strings.push_back(string);
    }
    return createArray(std::move(strings));
}

uint64_t standardUserDefaultsObject() {
    if (!ensureClasses()) return 0;
    {
        std::lock_guard lock(state().mutex);
        if (state().standardUserDefaults != 0) return state().standardUserDefaults;
    }
    void* object = objc::createWindowsHostObject(state().nsUserDefaultsClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    std::lock_guard lock(state().mutex);
    if (state().standardUserDefaults == 0) {
        state().standardUserDefaults = token;
        state().objects.emplace(token, ObjectPayload{ObjectKind::UserDefaults});
        return token;
    }
    return state().standardUserDefaults;
}

uint64_t processInfoObject() {
    if (!ensureClasses()) return 0;
    {
        std::lock_guard lock(state().mutex);
        if (state().processInfo != 0) return state().processInfo;
    }
    void* object = objc::createWindowsHostObject(state().nsProcessInfoClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    std::lock_guard lock(state().mutex);
    if (state().processInfo == 0) {
        state().processInfo = token;
        state().objects.emplace(token, ObjectPayload{ObjectKind::ProcessInfo});
        return token;
    }
    return state().processInfo;
}

uint64_t processNameObject() {
    std::string name;
    {
        std::lock_guard lock(state().mutex);
        if (state().processNameObject != 0) return state().processNameObject;
        name = state().processName;
    }
    const uint64_t token = createString(std::move(name));
    if (token == 0) return 0;
    std::lock_guard lock(state().mutex);
    if (state().processNameObject == 0) state().processNameObject = token;
    return state().processNameObject;
}

std::array<int64_t, 3> guestOperatingSystemVersion() {
    constexpr std::array<int64_t, 3> kDefault{15, 0, 0};
    const char* configured = std::getenv("MOSAIC_DARWIN_OS_VERSION");
    if (configured == nullptr || configured[0] == '\0') return kDefault;

    std::array<int64_t, 3> result{};
    std::string_view remaining(configured);
    size_t index = 0;
    while (!remaining.empty() && index < result.size()) {
        const size_t separator = remaining.find('.');
        const std::string_view component = remaining.substr(0, separator);
        uint64_t parsed = 0;
        const auto conversion = std::from_chars(
            component.data(), component.data() + component.size(), parsed);
        if (component.empty() || conversion.ec != std::errc{} ||
            conversion.ptr != component.data() + component.size() ||
            parsed > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
            return kDefault;
        }
        result[index++] = static_cast<int64_t>(parsed);
        if (separator == std::string_view::npos) {
            remaining = {};
            break;
        }
        remaining.remove_prefix(separator + 1);
    }
    if (!remaining.empty()) return kDefault;
    return result;
}

uint64_t processEnvironmentObject() {
    {
        std::lock_guard lock(state().mutex);
        if (state().processEnvironment != 0) return state().processEnvironment;
    }
    std::unordered_map<std::string, uint64_t> values;
    for (const char* entry : platform::environmentPointers()) {
        if (entry == nullptr) continue;
        const std::string_view text(entry);
        const size_t separator = text.find('=');
        if (separator == std::string_view::npos || separator == 0) continue;
        const uint64_t value = createString(std::string(text.substr(separator + 1)));
        if (value == 0) return 0;
        values.insert_or_assign(std::string(text.substr(0, separator)), value);
    }
    const uint64_t token = createDictionary(std::move(values));
    if (token == 0) return 0;
    std::lock_guard lock(state().mutex);
    if (state().processEnvironment == 0) state().processEnvironment = token;
    return state().processEnvironment;
}

bool defaultsKey(const exec::AArch64GuestServiceCallFrame& frame,
                 uint64_t token, std::string& key) {
    return token != 0 && win32FoundationStringValue(frame, token, key);
}

core::Status dispatchClassMessage(
    exec::AArch64GuestServiceCallFrame& frame,
    ObjectKind kind, std::string_view selector, bool& handled) {
    handled = true;
    if (kind == ObjectKind::String && selector == "stringWithUTF8String:") {
        std::string text;
        auto status = readGuestCString(frame, frame.generalPurpose[2], text,
                                       "NSString UTF-8 input");
        if (!status) return status;
        frame.generalPurpose[0] = createString(std::move(text));
        return core::Status::ok();
    }
    if (kind == ObjectKind::Array && selector == "array") {
        frame.generalPurpose[0] = createArray({});
        return core::Status::ok();
    }
    if (kind == ObjectKind::Array && selector == "arrayWithObject:") {
        frame.generalPurpose[0] = createArray({frame.generalPurpose[2]});
        return core::Status::ok();
    }
    if (kind == ObjectKind::Dictionary && selector == "dictionary") {
        frame.generalPurpose[0] = createDictionary({});
        return core::Status::ok();
    }
    if (kind == ObjectKind::ProcessInfo && selector == "processInfo") {
        frame.generalPurpose[0] = processInfoObject();
        if (frame.generalPurpose[0] == 0) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "NSProcessInfo singleton allocation failed");
        }
        return core::Status::ok();
    }
    if (kind == ObjectKind::UserDefaults && selector == "standardUserDefaults") {
        frame.generalPurpose[0] = standardUserDefaultsObject();
        if (frame.generalPurpose[0] == 0) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "NSUserDefaults singleton allocation failed");
        }
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchStringMessage(
    exec::AArch64GuestServiceCallFrame& frame,
    const ObjectPayload& object,
    std::string_view selector,
    bool& handled) {
    handled = true;
    if (selector == "init" || selector == "description") {
        frame.generalPurpose[0] = frame.generalPurpose[0];
        return core::Status::ok();
    }
    if (selector == "UTF8String" || selector == "fileSystemRepresentation") {
        frame.generalPurpose[0] = object.utf8Address;
        return core::Status::ok();
    }
    if (selector == "length" || selector == "lengthOfBytesUsingEncoding:") {
        frame.generalPurpose[0] = object.text.size();
        return core::Status::ok();
    }
    if (selector == "boolValue") {
        const bool truthy = object.text == "YES" || object.text == "true" ||
                            object.text == "TRUE" ||
                            std::strtoll(object.text.c_str(), nullptr, 10) != 0;
        frame.generalPurpose[0] = truthy ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "integerValue" || selector == "intValue" ||
        selector == "longLongValue") {
        frame.generalPurpose[0] = static_cast<uint64_t>(
            std::strtoll(object.text.c_str(), nullptr, 10));
        return core::Status::ok();
    }
    if (selector == "isEqualToString:" || selector == "isEqual:") {
        std::string other;
        frame.generalPurpose[0] =
            win32FoundationStringValue(frame, frame.generalPurpose[2], other) &&
                    other == object.text
                ? 1U
                : 0U;
        return core::Status::ok();
    }
    if (selector == "hash") {
        frame.generalPurpose[0] = std::hash<std::string>{}(object.text);
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchArrayMessage(
    exec::AArch64GuestServiceCallFrame& frame,
    const ObjectPayload& object,
    std::string_view selector,
    bool& handled) {
    handled = true;
    if (selector == "init") {
        frame.generalPurpose[0] = frame.generalPurpose[0];
        return core::Status::ok();
    }
    if (selector == "count") {
        frame.generalPurpose[0] = object.values.size();
        return core::Status::ok();
    }
    if (selector == "firstObject") {
        frame.generalPurpose[0] = object.values.empty() ? 0 : object.values.front();
        return core::Status::ok();
    }
    if (selector == "lastObject") {
        frame.generalPurpose[0] = object.values.empty() ? 0 : object.values.back();
        return core::Status::ok();
    }
    if (selector == "objectAtIndex:" || selector == "objectAtIndexedSubscript:") {
        const size_t index = static_cast<size_t>(frame.generalPurpose[2]);
        frame.generalPurpose[0] = index < object.values.size() ? object.values[index] : 0;
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchDictionaryMessage(
    exec::AArch64GuestServiceCallFrame& frame,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init") return core::Status::ok();
    if (selector == "count") {
        frame.generalPurpose[0] = object.keyedValues.size();
        return core::Status::ok();
    }
    if (selector == "objectForKey:" || selector == "objectForKeyedSubscript:" ||
        selector == "valueForKey:") {
        std::string key;
        if (!win32FoundationStringValue(frame, frame.generalPurpose[2], key)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        const auto found = object.keyedValues.find(key);
        frame.generalPurpose[0] = found == object.keyedValues.end() ? 0 : found->second;
        return core::Status::ok();
    }
    if (selector == "allKeys") {
        std::vector<uint64_t> keys;
        keys.reserve(object.keyedValues.size());
        for (const auto& [key, value] : object.keyedValues) {
            (void)value;
            const uint64_t string = createString(key);
            if (string == 0) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            keys.push_back(string);
        }
        frame.generalPurpose[0] = createArray(std::move(keys));
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchProcessInfoMessage(
    exec::AArch64GuestServiceCallFrame& frame, std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init") return core::Status::ok();
    if (selector == "processName") {
        frame.generalPurpose[0] = processNameObject();
        if (frame.generalPurpose[0] == 0) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "NSProcessInfo processName allocation failed");
        }
        return core::Status::ok();
    }
    if (selector == "environment") {
        frame.generalPurpose[0] = processEnvironmentObject();
        if (frame.generalPurpose[0] == 0) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "NSProcessInfo environment allocation failed");
        }
        return core::Status::ok();
    }
    if (selector == "operatingSystemVersion") {
        const auto version = guestOperatingSystemVersion();
        auto* destination = writableGuestBytes(
            frame, frame.indirectResult, sizeof(version));
        if (destination == nullptr) {
            return core::Status::error(
                core::StatusCode::InvalidFormat,
                "NSProcessInfo operatingSystemVersion result is not writable");
        }
        std::memcpy(destination, version.data(), sizeof(version));
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchUserDefaultsMessage(
    exec::AArch64GuestServiceCallFrame& frame, std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init") {
        return core::Status::ok();
    }
    if (selector == "synchronize") {
        frame.generalPurpose[0] = 1;
        return core::Status::ok();
    }

    std::string key;
    if (selector == "objectForKey:" || selector == "stringForKey:" ||
        selector == "boolForKey:" || selector == "integerForKey:" ||
        selector == "removeObjectForKey:") {
        if (!defaultsKey(frame, frame.generalPurpose[2], key)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        std::lock_guard lock(state().mutex);
        if (selector == "removeObjectForKey:") {
            state().defaultObjects.erase(key);
            state().defaultScalars.erase(key);
            return core::Status::ok();
        }
        if (selector == "objectForKey:" || selector == "stringForKey:") {
            const auto found = state().defaultObjects.find(key);
            frame.generalPurpose[0] = found == state().defaultObjects.end() ? 0 : found->second;
        } else {
            const auto found = state().defaultScalars.find(key);
            frame.generalPurpose[0] = found == state().defaultScalars.end() ? 0 : found->second;
        }
        return core::Status::ok();
    }

    if (selector == "setObject:forKey:" || selector == "setBool:forKey:" ||
        selector == "setInteger:forKey:") {
        if (!defaultsKey(frame, frame.generalPurpose[3], key))
            return core::Status::ok();
        std::lock_guard lock(state().mutex);
        if (selector == "setObject:forKey:") {
            if (frame.generalPurpose[2] == 0) state().defaultObjects.erase(key);
            else state().defaultObjects.insert_or_assign(key, frame.generalPurpose[2]);
            state().defaultScalars.erase(key);
        } else {
            state().defaultScalars.insert_or_assign(key, frame.generalPurpose[2]);
            state().defaultObjects.erase(key);
        }
        return core::Status::ok();
    }

    handled = false;
    return core::Status::ok();
}

}  // namespace

uint64_t win32FoundationStringConstant(std::string_view text) {
    return createString(std::string(text));
}

namespace {

// Exact values of the Foundation NSString constants that the Darwin
// Foundation ABI exports as data. A constant's value is not derivable from
// its name: NSLocaleCurrencyCode is "currency", NSURLErrorKey is "NSURL" and
// NSHelpAnchorErrorKey is "NSHelpAnchor". The values come from Apple's
// swift-corelibs-foundation (URLResourceKey.swift, NSLocale.swift,
// NSCalendar.swift, NSURLError.swift and NSError.swift); the KVO change keys
// match GNUstep libs-base Source/externs.m, which mirrors the Darwin ABI.
constexpr std::pair<std::string_view, std::string_view>
    kFoundationStringConstants[] = {
    {"NSCalendarIdentifierBuddhist", "buddhist"},
    {"NSCalendarIdentifierChinese", "chinese"},
    {"NSCalendarIdentifierCoptic", "coptic"},
    {"NSCalendarIdentifierEthiopicAmeteAlem", "ethiopic-amete-alem"},
    {"NSCalendarIdentifierEthiopicAmeteMihret", "ethiopic"},
    {"NSCalendarIdentifierGregorian", "gregorian"},
    {"NSCalendarIdentifierHebrew", "hebrew"},
    {"NSCalendarIdentifierIndian", "indian"},
    {"NSCalendarIdentifierIslamic", "islamic"},
    {"NSCalendarIdentifierIslamicCivil", "islamic-civil"},
    {"NSCalendarIdentifierISO8601", "iso8601"},
    {"NSCalendarIdentifierJapanese", "japanese"},
    {"NSCalendarIdentifierPersian", "persian"},
    {"NSCalendarIdentifierRepublicOfChina", "roc"},
    {"NSHelpAnchorErrorKey", "NSHelpAnchor"},
    {"NSKeyValueChangeIndexesKey", "indexes"},
    {"NSKeyValueChangeKindKey", "kind"},
    {"NSKeyValueChangeNewKey", "new"},
    {"NSKeyValueChangeNotificationIsPriorKey", "notificationIsPrior"},
    {"NSKeyValueChangeOldKey", "old"},
    {"NSLocaleAlternateQuotationBeginDelimiterKey", "kCFLocaleAlternateQuotationBeginDelimiterKey"},
    {"NSLocaleAlternateQuotationEndDelimiterKey", "kCFLocaleAlternateQuotationEndDelimiterKey"},
    {"NSLocaleCalendar", "kCFLocaleCalendarKey"},
    {"NSLocaleCollationIdentifier", "collation"},
    {"NSLocaleCollatorIdentifier", "kCFLocaleCollatorIdentifierKey"},
    {"NSLocaleCountryCode", "kCFLocaleCountryCodeKey"},
    {"NSLocaleCurrencyCode", "currency"},
    {"NSLocaleCurrencySymbol", "kCFLocaleCurrencySymbolKey"},
    {"NSLocaleDecimalSeparator", "kCFLocaleDecimalSeparatorKey"},
    {"NSLocaleExemplarCharacterSet", "kCFLocaleExemplarCharacterSetKey"},
    {"NSLocaleGroupingSeparator", "kCFLocaleGroupingSeparatorKey"},
    {"NSLocaleIdentifier", "kCFLocaleIdentifierKey"},
    {"NSLocaleLanguageCode", "kCFLocaleLanguageCodeKey"},
    {"NSLocaleQuotationBeginDelimiterKey", "kCFLocaleQuotationBeginDelimiterKey"},
    {"NSLocaleQuotationEndDelimiterKey", "kCFLocaleQuotationEndDelimiterKey"},
    {"NSLocaleScriptCode", "kCFLocaleScriptCodeKey"},
    {"NSLocaleUsesMetricSystem", "kCFLocaleUsesMetricSystemKey"},
    {"NSLocaleVariantCode", "kCFLocaleVariantCodeKey"},
    {"NSMachErrorDomain", "NSMachErrorDomain"},
    {"NSPOSIXErrorDomain", "NSPOSIXErrorDomain"},
    {"NSStringEncodingErrorKey", "NSStringEncodingErrorKey"},
    {"NSURLAttributeModificationDateKey", "NSURLAttributeModificationDateKey"},
    {"NSURLContentAccessDateKey", "NSURLContentAccessDateKey"},
    {"NSURLContentModificationDateKey", "NSURLContentModificationDateKey"},
    {"NSURLCreationDateKey", "NSURLCreationDateKey"},
    {"NSURLErrorDomain", "NSURLErrorDomain"},
    {"NSURLErrorFailingURLErrorKey", "NSErrorFailingURLKey"},
    {"NSURLErrorFailingURLPeerTrustErrorKey", "NSURLErrorFailingURLPeerTrustErrorKey"},
    {"NSURLErrorFailingURLStringErrorKey", "NSErrorFailingURLStringKey"},
    {"NSURLErrorKey", "NSURL"},
    {"NSURLFileAllocatedSizeKey", "NSURLFileAllocatedSizeKey"},
    {"NSURLFileResourceIdentifierKey", "NSURLFileResourceIdentifierKey"},
    {"NSURLFileResourceTypeKey", "NSURLFileResourceTypeKey"},
    {"NSURLFileSecurityKey", "NSURLFileSecurityKey"},
    {"NSURLFileSizeKey", "NSURLFileSizeKey"},
    {"NSURLHasHiddenExtensionKey", "NSURLHasHiddenExtensionKey"},
    {"NSURLIsAliasFileKey", "NSURLIsAliasFileKey"},
    {"NSURLIsDirectoryKey", "NSURLIsDirectoryKey"},
    {"NSURLIsExcludedFromBackupKey", "NSURLIsExcludedFromBackupKey"},
    {"NSURLIsExecutableKey", "NSURLIsExecutableKey"},
    {"NSURLIsHiddenKey", "NSURLIsHiddenKey"},
    {"NSURLIsMountTriggerKey", "NSURLIsMountTriggerKey"},
    {"NSURLIsPackageKey", "NSURLIsPackageKey"},
    {"NSURLIsReadableKey", "NSURLIsReadableKey"},
    {"NSURLIsRegularFileKey", "NSURLIsRegularFileKey"},
    {"NSURLIsSymbolicLinkKey", "NSURLIsSymbolicLinkKey"},
    {"NSURLIsSystemImmutableKey", "NSURLIsSystemImmutableKey"},
    {"NSURLIsUbiquitousItemKey", "NSURLIsUbiquitousItemKey"},
    {"NSURLIsUserImmutableKey", "NSURLIsUserImmutableKey"},
    {"NSURLIsVolumeKey", "NSURLIsVolumeKey"},
    {"NSURLIsWritableKey", "NSURLIsWritableKey"},
    {"NSURLLabelNumberKey", "NSURLLabelNumberKey"},
    {"NSURLLinkCountKey", "NSURLLinkCountKey"},
    {"NSURLLocalizedLabelKey", "NSURLLocalizedLabelKey"},
    {"NSURLLocalizedNameKey", "NSURLLocalizedNameKey"},
    {"NSURLLocalizedTypeDescriptionKey", "NSURLLocalizedTypeDescriptionKey"},
    {"NSURLNameKey", "NSURLNameKey"},
    {"NSURLParentDirectoryURLKey", "NSURLParentDirectoryURLKey"},
    {"NSURLPathKey", "NSURLPathKey"},
    {"NSURLPreferredIOBlockSizeKey", "NSURLPreferredIOBlockSizeKey"},
    {"NSURLTotalFileAllocatedSizeKey", "NSURLTotalFileAllocatedSizeKey"},
    {"NSURLTotalFileSizeKey", "NSURLTotalFileSizeKey"},
    {"NSURLTypeIdentifierKey", "NSURLTypeIdentifierKey"},
    {"NSURLUbiquitousItemDownloadingErrorKey", "NSURLUbiquitousItemDownloadingErrorKey"},
    {"NSURLUbiquitousItemDownloadingStatusKey", "NSURLUbiquitousItemDownloadingStatusKey"},
    {"NSURLUbiquitousItemHasUnresolvedConflictsKey", "NSURLUbiquitousItemHasUnresolvedConflictsKey"},
    {"NSURLUbiquitousItemIsDownloadingKey", "NSURLUbiquitousItemIsDownloadingKey"},
    {"NSURLUbiquitousItemIsUploadedKey", "NSURLUbiquitousItemIsUploadedKey"},
    {"NSURLUbiquitousItemIsUploadingKey", "NSURLUbiquitousItemIsUploadingKey"},
    {"NSURLUbiquitousItemUploadingErrorKey", "NSURLUbiquitousItemUploadingErrorKey"},
    {"NSURLVolumeAvailableCapacityKey", "NSURLVolumeAvailableCapacityKey"},
    {"NSURLVolumeCreationDateKey", "NSURLVolumeCreationDateKey"},
    {"NSURLVolumeIdentifierKey", "NSURLVolumeIdentifierKey"},
    {"NSURLVolumeIsAutomountedKey", "NSURLVolumeIsAutomountedKey"},
    {"NSURLVolumeIsBrowsableKey", "NSURLVolumeIsBrowsableKey"},
    {"NSURLVolumeIsEjectableKey", "NSURLVolumeIsEjectableKey"},
    {"NSURLVolumeIsInternalKey", "NSURLVolumeIsInternalKey"},
    {"NSURLVolumeIsJournalingKey", "NSURLVolumeIsJournalingKey"},
    {"NSURLVolumeIsLocalKey", "NSURLVolumeIsLocalKey"},
    {"NSURLVolumeIsReadOnlyKey", "NSURLVolumeIsReadOnlyKey"},
    {"NSURLVolumeIsRemovableKey", "NSURLVolumeIsRemovableKey"},
    {"NSURLVolumeLocalizedFormatDescriptionKey", "NSURLVolumeLocalizedFormatDescriptionKey"},
    {"NSURLVolumeLocalizedNameKey", "NSURLVolumeLocalizedNameKey"},
    {"NSURLVolumeMaximumFileSizeKey", "NSURLVolumeMaximumFileSizeKey"},
    {"NSURLVolumeNameKey", "NSURLVolumeNameKey"},
    {"NSURLVolumeResourceCountKey", "NSURLVolumeResourceCountKey"},
    {"NSURLVolumeSupportsAdvisoryFileLockingKey", "NSURLVolumeSupportsAdvisoryFileLockingKey"},
    {"NSURLVolumeSupportsCasePreservedNamesKey", "NSURLVolumeSupportsCasePreservedNamesKey"},
    {"NSURLVolumeSupportsCaseSensitiveNamesKey", "NSURLVolumeSupportsCaseSensitiveNamesKey"},
    {"NSURLVolumeSupportsExtendedSecurityKey", "NSURLVolumeSupportsExtendedSecurityKey"},
    {"NSURLVolumeSupportsHardLinksKey", "NSURLVolumeSupportsHardLinksKey"},
    {"NSURLVolumeSupportsJournalingKey", "NSURLVolumeSupportsJournalingKey"},
    {"NSURLVolumeSupportsPersistentIDsKey", "NSURLVolumeSupportsPersistentIDsKey"},
    {"NSURLVolumeSupportsRenamingKey", "NSURLVolumeSupportsRenamingKey"},
    {"NSURLVolumeSupportsRootDirectoryDatesKey", "NSURLVolumeSupportsRootDirectoryDatesKey"},
    {"NSURLVolumeSupportsSparseFilesKey", "NSURLVolumeSupportsSparseFilesKey"},
    {"NSURLVolumeSupportsSymbolicLinksKey", "NSURLVolumeSupportsSymbolicLinksKey"},
    {"NSURLVolumeSupportsVolumeSizesKey", "NSURLVolumeSupportsVolumeSizesKey"},
    {"NSURLVolumeSupportsZeroRunsKey", "NSURLVolumeSupportsZeroRunsKey"},
    {"NSURLVolumeTotalCapacityKey", "NSURLVolumeTotalCapacityKey"},
    {"NSURLVolumeURLForRemountingKey", "NSURLVolumeURLForRemountingKey"},
    {"NSURLVolumeURLKey", "NSURLVolumeURLKey"},
    {"NSURLVolumeUUIDStringKey", "NSURLVolumeUUIDStringKey"},
    {"NSArgumentDomain", "NSArgumentDomain"},
    {"NSAverageKeyValueOperator", "@avg"},
    {"NSBundleDidLoadNotification", "NSBundleDidLoadNotification"},
    {"NSCountKeyValueOperator", "@count"},
    {"NSDebugDescriptionErrorKey", "NSDebugDescription"},
    {"NSDistinctUnionOfArraysKeyValueOperator", "@distinctUnionOfArrays"},
    {"NSDistinctUnionOfObjectsKeyValueOperator", "@distinctUnionOfObjects"},
    {"NSDistinctUnionOfSetsKeyValueOperator", "@distinctUnionOfSets"},
    {"NSExtensionPointName", "NSExtensionPointName"},
    {"NSFileAppendOnly", "NSFileAppendOnly"},
    {"NSFileBusy", "NSFileBusy"},
    {"NSFileCreationDate", "NSFileCreationDate"},
    {"NSFileDeviceIdentifier", "NSFileDeviceIdentifier"},
    {"NSFileExtensionHidden", "NSFileExtensionHidden"},
    {"NSFileGroupOwnerAccountID", "NSFileGroupOwnerAccountID"},
    {"NSFileGroupOwnerAccountName", "NSFileGroupOwnerAccountName"},
    {"NSFileHFSCreatorCode", "NSFileHFSCreatorCode"},
    {"NSFileHFSTypeCode", "NSFileHFSTypeCode"},
    {"NSFileHandleDataAvailableNotification", "NSFileHandleDataAvailableNotification"},
    {"NSFileHandleNotificationDataItem", "NSFileHandleNotificationDataItem"},
    {"NSFileHandleOperationException", "NSFileHandleOperationException"},
    {"NSFileHandleReadCompletionNotification", "NSFileHandleReadCompletionNotification"},
    {"NSFileModificationDate", "NSFileModificationDate"},
    {"NSFileOwnerAccountID", "NSFileOwnerAccountID"},
    {"NSFileOwnerAccountName", "NSFileOwnerAccountName"},
    {"NSFilePosixPermissions", "NSFilePosixPermissions"},
    {"NSFileReferenceCount", "NSFileReferenceCount"},
    {"NSFileSize", "NSFileSize"},
    {"NSFileSystemFileNumber", "NSFileSystemFileNumber"},
    {"NSFileSystemFreeNodes", "NSFileSystemFreeNodes"},
    {"NSFileSystemFreeSize", "NSFileSystemFreeSize"},
    {"NSFileSystemNodes", "NSFileSystemNodes"},
    {"NSFileSystemNumber", "NSFileSystemNumber"},
    {"NSFileSystemSize", "NSFileSystemSize"},
    {"NSFileType", "NSFileType"},
    {"NSFileTypeBlockSpecial", "NSFileTypeBlockSpecial"},
    {"NSFileTypeCharacterSpecial", "NSFileTypeCharacterSpecial"},
    {"NSFileTypeDirectory", "NSFileTypeDirectory"},
    {"NSFileTypeRegular", "NSFileTypeRegular"},
    {"NSFileTypeSocket", "NSFileTypeSocket"},
    {"NSFileTypeSymbolicLink", "NSFileTypeSymbolicLink"},
    {"NSFileTypeUnknown", "NSFileTypeUnknown"},
    {"NSKeyedArchiveRootObjectKey", "root"},
    {"NSLinguisticTagConjunction", "NSLinguisticTagConjunction"},
    {"NSLinguisticTagDeterminer", "NSLinguisticTagDeterminer"},
    {"NSLinguisticTagInterjection", "NSLinguisticTagInterjection"},
    {"NSLinguisticTagNumber", "NSLinguisticTagNumber"},
    {"NSLinguisticTagParticle", "NSLinguisticTagParticle"},
    {"NSLinguisticTagPreposition", "NSLinguisticTagPreposition"},
    {"NSLinguisticTagSchemeLemma", "NSLinguisticTagSchemeLemma"},
    {"NSLinguisticTagSchemeLexicalClass", "NSLinguisticTagSchemeLexicalClass"},
    {"NSLocalizedFailureErrorKey", "NSLocalizedFailure"},
    {"NSMaximumKeyValueOperator", "@max"},
    {"NSMetadataQueryDidFinishGatheringNotification", "NSMetadataQueryDidFinishGatheringNotification"},
    {"NSMetadataQueryLocalComputerScope", "NSMetadataQueryLocalComputerScope"},
    {"NSMinimumKeyValueOperator", "@min"},
    {"NSMultipleUnderlyingErrorsKey", "NSMultipleUnderlyingErrors"},
    {"NSOSStatusErrorDomain", "NSOSStatusErrorDomain"},
    {"NSObjectNotAvailableException", "NSObjectNotAvailableException"},
    {"NSPortDidBecomeInvalidNotification", "NSPortDidBecomeInvalidNotification"},
    {"NSProgressFileOperationKindDownloading", "NSProgressFileOperationKindDownloading"},
    {"NSProgressFileOperationKindKey", "NSProgressFileOperationKindKey"},
    {"NSProgressKindFile", "NSProgressKindFile"},
    {"NSRegistrationDomain", "NSRegistrationDomain"},
    {"NSSumKeyValueOperator", "@sum"},
    {"NSURLAuthenticationMethodServerTrust", "NSURLAuthenticationMethodServerTrust"},
    {"NSURLFileScheme", "file"},
    {"NSURLProtectionSpaceHTTPS", "https"},
    {"NSUndoManagerWillRedoChangeNotification", "NSUndoManagerWillRedoChangeNotification"},
    {"NSUndoManagerWillUndoChangeNotification", "NSUndoManagerWillUndoChangeNotification"},
    {"NSUnionOfArraysKeyValueOperator", "@unionOfArrays"},
    {"NSUnionOfObjectsKeyValueOperator", "@unionOfObjects"},
    {"NSUnionOfSetsKeyValueOperator", "@unionOfSets"},
};

/// A data import resolves to the address of the exported variable, not to the
/// object itself, so every constant needs one stable pointer-sized slot.
struct DataSlotState {
    std::mutex mutex;
    std::unordered_map<std::string, uint64_t> slots;
};

DataSlotState& dataSlotState() {
    static DataSlotState value;
    return value;
}

uint64_t allocateDataBlockLocked(size_t size, size_t alignment = 16) {
    auto& value = state();
    const size_t aligned = (value.dataArenaOffset + alignment - 1U) &
                           ~(alignment - 1U);
    if (aligned > value.dataArena.size() ||
        size > value.dataArena.size() - aligned) {
        return 0;
    }
    auto* pointer = value.dataArena.data() + aligned;
    std::memset(pointer, 0, size);
    value.dataArenaOffset = aligned + size;
    return reinterpret_cast<uint64_t>(pointer);
}

uint64_t allocateDataSlot(std::string_view symbol, uint64_t value) {
    auto& slots = dataSlotState();
    std::lock_guard lock(slots.mutex);
    if (const auto existing = slots.slots.find(std::string(symbol));
        existing != slots.slots.end()) {
        return existing->second;
    }
    uint64_t address = 0;
    {
        std::lock_guard stateLock(state().mutex);
        address = allocateDataBlockLocked(8);
        if (address != 0) {
            std::memcpy(reinterpret_cast<void*>(address), &value, sizeof(value));
        }
    }
    if (address == 0) return 0;
    slots.slots.emplace(std::string(symbol), address);
    return address;
}

uint64_t allocateNamedDataBlock(std::string_view symbol, size_t size) {
    auto& slots = dataSlotState();
    std::lock_guard lock(slots.mutex);
    if (const auto existing = slots.slots.find(std::string(symbol));
        existing != slots.slots.end()) {
        return existing->second;
    }
    uint64_t address = 0;
    {
        std::lock_guard stateLock(state().mutex);
        address = allocateDataBlockLocked(size);
    }
    if (address == 0) return 0;
    slots.slots.emplace(std::string(symbol), address);
    return address;
}

bool foundationStringConstantSlot(std::string_view symbol, uint64_t& address) {
    const auto found = std::find_if(
        std::begin(kFoundationStringConstants), std::end(kFoundationStringConstants),
        [&](const auto& entry) { return entry.first == symbol; });
    if (found == std::end(kFoundationStringConstants)) return false;
    const uint64_t object = createString(std::string(found->second));
    if (object == 0) return false;
    address = allocateDataSlot(symbol, object);
    return address != 0;
}

bool nullDataSlot(std::string_view symbol, uint64_t& address) {
    // NSDataDeallocatorFree/Unmap/VM are exported block objects, not
    // functions. A NULL slot keeps the image linkable; allocating NSData with
    // an explicit deallocator stays unsupported until host block trampolines
    // exist.
    constexpr std::string_view kSymbols[] = {
        "NSDataDeallocatorFree", "NSDataDeallocatorUnmap", "NSDataDeallocatorVM"};
    if (std::find(std::begin(kSymbols), std::end(kSymbols), symbol) ==
        std::end(kSymbols)) {
        return false;
    }
    address = allocateDataSlot(symbol, 0);
    return address != 0;
}

}  // namespace

bool win32FoundationDataSymbol(std::string_view symbolName,
                               uint64_t& guestAddress) {
    const auto symbol = bareSymbol(symbolName);
    if (foundationStringConstantSlot(symbol, guestAddress)) return true;
    if (nullDataSlot(symbol, guestAddress)) return true;
    if (symbol == "NSFoundationVersionNumber") {
        // Deprecated coarse version gate. Mosaic presents a modern Foundation
        // generation so guests take their current-OS paths.
        const uint64_t slot = allocateNamedDataBlock("NSFoundationVersionNumber", 8);
        if (slot == 0) return false;
        const double value = 2000.0;
        std::memcpy(reinterpret_cast<void*>(slot), &value, sizeof(value));
        guestAddress = slot;
        return true;
    }
    if (symbol == "NSZeroRect" || symbol == "NSEdgeInsetsZero") {
        const uint64_t block = allocateNamedDataBlock(symbol, 32);
        if (block == 0) return false;
        guestAddress = block;
        return true;
    }
    if (symbol == "NSZombieEnabled") {
        const uint64_t slot = allocateNamedDataBlock("NSZombieEnabled", 8);
        if (slot == 0) return false;
        guestAddress = slot;
        return true;
    }
    if (symbol == "NSObjectMapKeyCallBacks" ||
        symbol == "NSIntegerMapValueCallBacks" ||
        symbol == "NSOwnedPointerMapValueCallBacks") {
        const uint64_t block = allocateNamedDataBlock(symbol, 96);
        if (block == 0) return false;
        guestAddress = block;
        return true;
    }
    return false;
}

uint64_t win32FoundationExceptionTypeSlot(std::string_view className) {
    std::string key = "OBJC_EHTYPE_$_";
    key.append(className);
    const uint64_t block = allocateNamedDataBlock(key, 64);
    if (block != 0) {
        if (void* cls = objc::nativeClass(className); cls != nullptr) {
            std::memcpy(reinterpret_cast<void*>(block), &cls, sizeof(cls));
        }
    }
    return block;
}

uint64_t win32FoundationEmptyArray() {
    return createArray({});
}

uint64_t win32FoundationEmptyDictionary() {
    return createDictionary({});
}

bool win32FoundationStringValue(
    const exec::AArch64GuestServiceCallFrame& frame,
    uint64_t objectToken, std::string& out) {
    {
        std::lock_guard lock(state().mutex);
        const auto found = state().objects.find(objectToken);
        if (found != state().objects.end() &&
            found->second.kind == ObjectKind::String) {
            out = found->second.text;
            return true;
        }
    }
    const auto* header = readableGuestBytes(frame, objectToken, 32);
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

void win32FoundationSetProcessName(std::string_view processName) {
    std::lock_guard lock(state().mutex);
    state().processName = processName.empty() ? "mosaic" : std::string(processName);
    state().processNameObject = 0;
    state().processEnvironment = 0;
}

Win32FoundationRuntimeData win32FoundationRuntimeData() noexcept {
    auto& value = state();
    return {reinterpret_cast<uint64_t>(value.stringArena.data()),
            value.stringArena.size(),
            reinterpret_cast<uint64_t>(value.dataArena.data()),
            value.dataArena.size()};
}

bool allocateWin32FoundationObject(uint64_t classToken,
                                   uint64_t& objectToken) {
    objectToken = 0;
    const auto kind = classKind(classToken);
    if (!kind.has_value()) return false;

    if (*kind == ObjectKind::String) objectToken = createString({});
    else if (*kind == ObjectKind::Array) objectToken = createArray({});
    else if (*kind == ObjectKind::Dictionary) objectToken = createDictionary({});
    else if (*kind == ObjectKind::UserDefaults || *kind == ObjectKind::ProcessInfo) {
        void* object = objc::createWindowsHostObject(
            reinterpret_cast<void*>(classToken));
        objectToken = reinterpret_cast<uint64_t>(object);
        if (objectToken != 0) {
            std::lock_guard lock(state().mutex);
            state().objects.emplace(objectToken, ObjectPayload{*kind});
        }
    } else {
        void* object = objc::createWindowsHostObject(
            reinterpret_cast<void*>(classToken));
        objectToken = reinterpret_cast<uint64_t>(object);
        if (objectToken != 0) {
            std::lock_guard lock(state().mutex);
            state().objects.emplace(objectToken, ObjectPayload{});
        }
    }
    return objectToken != 0;
}
core::Status dispatchWin32FoundationMessage(
    exec::AArch64GuestServiceCallFrame& frame,
    bool& handled) {
    handled = false;
    const uint64_t receiver = frame.generalPurpose[0];
    const std::string_view selector = objc::selectorName(frame.generalPurpose[1]);

    if (const auto kind = classKind(receiver); kind.has_value()) {
        return dispatchClassMessage(frame, *kind, selector, handled);
    }

    ObjectPayload payload;
    bool tracked = false;
    {
        std::lock_guard lock(state().mutex);
        const auto found = state().objects.find(receiver);
        if (found != state().objects.end()) {
            payload = found->second;
            tracked = true;
        }
    }
    if (!tracked) {
        // NSString constants live in the guest's __cfstring section as
        // {isa, flags, cString, length}. The isa slot is a relocated
        // CFConstantStringClassReference data import, so compare it against
        // the host class instead of expecting an object-map entry.
        uint64_t isa = 0;
        auto& value = state();
        if (!readGuestScalar(frame, receiver, isa) ||
            value.nsConstantStringClass == nullptr ||
            isa != reinterpret_cast<uint64_t>(value.nsConstantStringClass)) {
            return core::Status::ok();
        }
        uint64_t bytes = 0;
        int64_t length = 0;
        if (!readGuestScalar(frame, receiver + 2U * sizeof(uint64_t), bytes) ||
            !readGuestScalar(frame, receiver + 3U * sizeof(uint64_t), length) ||
            length < 0 || length > (1 << 20)) {
            return core::Status::ok();
        }
        payload.kind = ObjectKind::String;
        payload.utf8Address = bytes;
        if (bytes != 0) {
            if (const auto* text = readableGuestBytes(
                    frame, bytes, static_cast<size_t>(length));
                text != nullptr) {
                payload.text.assign(reinterpret_cast<const char*>(text),
                                    static_cast<size_t>(length));
            }
        }
    }

    if (payload.kind == ObjectKind::String)
        return dispatchStringMessage(frame, payload, selector, handled);
    if (payload.kind == ObjectKind::Array)
        return dispatchArrayMessage(frame, payload, selector, handled);
    if (payload.kind == ObjectKind::Dictionary)
        return dispatchDictionaryMessage(frame, payload, selector, handled);
    if (payload.kind == ObjectKind::UserDefaults)
        return dispatchUserDefaultsMessage(frame, selector, handled);
    if (payload.kind == ObjectKind::ProcessInfo)
        return dispatchProcessInfoMessage(frame, selector, handled);
    if (selector == "init") {
        frame.generalPurpose[0] = receiver;
        handled = true;
    }
    return core::Status::ok();
}

namespace {

double laneDouble(const exec::AArch64GuestServiceCallFrame& frame, size_t index) {
    double value = 0.0;
    std::memcpy(&value, &frame.vectors[index][0], sizeof(value));
    return value;
}

void setLaneDouble(exec::AArch64GuestServiceCallFrame& frame, size_t index,
                   double value) {
    std::memcpy(&frame.vectors[index][0], &value, sizeof(value));
    frame.vectors[index][1] = 0;
}

struct FoundationPoint {
    double x = 0.0;
    double y = 0.0;
};

struct FoundationSize {
    double width = 0.0;
    double height = 0.0;
};

struct FoundationRect {
    double x = 0.0;
    double y = 0.0;
    double width = 0.0;
    double height = 0.0;
};

FoundationPoint readFoundationPoint(
    const exec::AArch64GuestServiceCallFrame& frame, size_t base = 0) {
    return {laneDouble(frame, base), laneDouble(frame, base + 1)};
}

void writeFoundationPoint(exec::AArch64GuestServiceCallFrame& frame,
                          const FoundationPoint& point, size_t base = 0) {
    setLaneDouble(frame, base, point.x);
    setLaneDouble(frame, base + 1, point.y);
}

FoundationSize readFoundationSize(
    const exec::AArch64GuestServiceCallFrame& frame, size_t base = 0) {
    return {laneDouble(frame, base), laneDouble(frame, base + 1)};
}

FoundationRect readFoundationRect(
    const exec::AArch64GuestServiceCallFrame& frame, size_t base = 0) {
    return {laneDouble(frame, base), laneDouble(frame, base + 1),
            laneDouble(frame, base + 2), laneDouble(frame, base + 3)};
}

void writeFoundationRect(exec::AArch64GuestServiceCallFrame& frame,
                         const FoundationRect& rect, size_t base = 0) {
    setLaneDouble(frame, base, rect.x);
    setLaneDouble(frame, base + 1, rect.y);
    setLaneDouble(frame, base + 2, rect.width);
    setLaneDouble(frame, base + 3, rect.height);
}

core::Status writeFoundationGuest(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t address,
    const void* value, size_t size, std::string_view label) {
    if (address == 0) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   std::string(label) + " is null");
    }
    auto* out = writableGuestBytes(frame, address, size);
    if (out == nullptr) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   std::string(label) + " is unmapped");
    }
    std::memcpy(out, value, size);
    return core::Status::ok();
}

std::string formatFoundationValue(double value) {
    char text[64] = {};
    std::snprintf(text, sizeof(text), "%.16g", value);
    return text;
}

uint64_t createFoundationString(std::string text) {
    return createString(std::move(text));
}

}  // namespace

core::Status bindWin32FoundationFunction(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress,
    bool& handled) {
    const auto symbol = bareSymbol(symbolName);

    if (symbol == "NSPageSize") {
        handled = true;
        return bindWin32ProviderCall(
            "Foundation", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = kFoundationPageSize;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "NSRoundUpToMultipleOfPageSize" ||
        symbol == "NSRoundDownToMultipleOfPageSize") {
        handled = true;
        const bool roundUp = symbol == "NSRoundUpToMultipleOfPageSize";
        return bindWin32ProviderCall(
            "Foundation", symbolName, bridge,
            [roundUp](auto& frame) {
                const uint64_t bytes = frame.generalPurpose[0];
                frame.generalPurpose[0] = roundUp
                    ? (bytes + kFoundationPageSize - 1U) &
                          ~(kFoundationPageSize - 1U)
                    : bytes & ~(kFoundationPageSize - 1U);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "NSCopyMemoryPages") {
        handled = true;
        return bindWin32ProviderCall(
            "Foundation", symbolName, bridge,
            [](auto& frame) {
                const auto count = static_cast<size_t>(frame.generalPurpose[2]);
                if (count == 0) return core::Status::ok();
                const auto* source =
                    readableGuestBytes(frame, frame.generalPurpose[0], count);
                auto* destination =
                    writableGuestBytes(frame, frame.generalPurpose[1], count);
                if (source == nullptr || destination == nullptr) {
                    return core::Status::error(
                        core::StatusCode::InvalidFormat,
                        "NSCopyMemoryPages range is not mapped");
                }
                std::memcpy(destination, source, count);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "NSLog" || symbol == "NSLogv") {
        handled = true;
        // Varargs cannot be consumed safely from the bridge frame: %@ and
        // pointer-sized arguments have no portable va_list representation.
        // Emit the format text itself and leave the arguments untouched.
        return bindWin32ProviderCall(
            "Foundation", symbolName, bridge,
            [](auto& frame) {
                std::string format;
                if (win32FoundationStringValue(
                        frame, frame.generalPurpose[0], format)) {
                    std::fprintf(stderr, "%s\n", format.c_str());
                }
                return core::Status::ok();
            }, guestAddress);
    }
    constexpr std::string_view kDecimalFunctions[] = {
        "NSDecimalAdd",       "NSDecimalSubtract", "NSDecimalMultiply",
        "NSDecimalDivide",    "NSDecimalPower",    "NSDecimalCompare",
        "NSDecimalCompact",   "NSDecimalString",
    };
    {
        const auto decimal = std::find(std::begin(kDecimalFunctions),
                                       std::end(kDecimalFunctions), symbol);
        if (decimal != std::end(kDecimalFunctions)) {
            handled = true;
            const std::string name(*decimal);
            return bindWin32ProviderCall(
                "Foundation", symbolName, bridge,
                [name](auto&) {
                    return core::Status::error(
                        core::StatusCode::Unsupported,
                        "Foundation decimal arithmetic is not implemented on "
                        "Win32: " + name);
                }, guestAddress);
        }
    }

    // ---- Geometry helpers --------------------------------------------------
    const auto geometryResult = [&](auto handler) -> core::Status {
        handled = true;
        return bindWin32ProviderCall("Foundation", symbolName, bridge,
                                     std::move(handler), guestAddress);
    };
    if (symbol == "NSEqualPoints") {
        return geometryResult([](auto& frame) {
            const auto a = readFoundationPoint(frame, 0);
            const auto b = readFoundationPoint(frame, 2);
            frame.generalPurpose[0] = (a.x == b.x && a.y == b.y) ? 1U : 0U;
            return core::Status::ok();
        });
    }
    if (symbol == "NSEqualSizes") {
        return geometryResult([](auto& frame) {
            const auto a = readFoundationSize(frame, 0);
            const auto b = readFoundationSize(frame, 2);
            frame.generalPurpose[0] =
                (a.width == b.width && a.height == b.height) ? 1U : 0U;
            return core::Status::ok();
        });
    }
    if (symbol == "NSEqualRects") {
        return geometryResult([](auto& frame) {
            const auto a = readFoundationRect(frame, 0);
            const auto b = readFoundationRect(frame, 4);
            frame.generalPurpose[0] = (a.x == b.x && a.y == b.y &&
                                       a.width == b.width &&
                                       a.height == b.height) ? 1U : 0U;
            return core::Status::ok();
        });
    }
    if (symbol == "NSEdgeInsetsEqual") {
        return geometryResult([](auto& frame) {
            for (size_t index = 0; index < 4; ++index) {
                if (laneDouble(frame, index) != laneDouble(frame, index + 4)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
            }
            frame.generalPurpose[0] = 1;
            return core::Status::ok();
        });
    }
    if (symbol == "NSContainsRect") {
        return geometryResult([](auto& frame) {
            const auto a = readFoundationRect(frame, 0);
            const auto b = readFoundationRect(frame, 4);
            const bool contained = b.width > 0 && b.height > 0 &&
                a.width > 0 && a.height > 0 &&
                b.x >= a.x && b.y >= a.y &&
                b.x + b.width <= a.x + a.width &&
                b.y + b.height <= a.y + a.height;
            frame.generalPurpose[0] = contained ? 1U : 0U;
            return core::Status::ok();
        });
    }
    if (symbol == "NSDivideRect") {
        return geometryResult([](auto& frame) {
            const auto in = readFoundationRect(frame, 0);
            const uint64_t slicePtr = frame.generalPurpose[0];
            const uint64_t remainderPtr = frame.generalPurpose[1];
            const double amount = laneDouble(frame, 4);
            const uint32_t edge = static_cast<uint32_t>(frame.generalPurpose[2]);
            FoundationRect slice = in;
            FoundationRect remainder = in;
            if (edge == 0) {  // NSMinXEdge
                slice = {in.x, in.y, amount, in.height};
                remainder = {in.x + amount, in.y, in.width - amount, in.height};
            } else if (edge == 1) {  // NSMinYEdge
                slice = {in.x, in.y, in.width, amount};
                remainder = {in.x, in.y + amount, in.width, in.height - amount};
            } else if (edge == 2) {  // NSMaxXEdge
                slice = {in.x + in.width - amount, in.y, amount, in.height};
                remainder = {in.x, in.y, in.width - amount, in.height};
            } else {  // NSMaxYEdge
                slice = {in.x, in.y + in.height - amount, in.width, amount};
                remainder = {in.x, in.y, in.width, in.height - amount};
            }
            const double sliceValues[4] = {slice.x, slice.y, slice.width, slice.height};
            const double remainderValues[4] = {remainder.x, remainder.y,
                                               remainder.width, remainder.height};
            auto status = writeFoundationGuest(frame, slicePtr, sliceValues, 32,
                                               "NSDivideRect slice");
            if (!status) return status;
            status = writeFoundationGuest(frame, remainderPtr, remainderValues, 32,
                                          "NSDivideRect remainder");
            if (!status) return status;
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        });
    }
    if (symbol == "NSInsetRect" || symbol == "NSOffsetRect") {
        return geometryResult([symbol](auto& frame) {
            auto rect = readFoundationRect(frame, 0);
            const double dx = laneDouble(frame, 4);
            const double dy = laneDouble(frame, 5);
            if (symbol == "NSInsetRect") {
                rect.x += dx; rect.y += dy;
                rect.width -= 2.0 * dx; rect.height -= 2.0 * dy;
            } else {
                rect.x += dx; rect.y += dy;
            }
            writeFoundationRect(frame, rect, 0);
            return core::Status::ok();
        });
    }
    if (symbol == "NSIntegralRect" || symbol == "NSIntegralRectWithOptions") {
        return geometryResult([symbol](auto& frame) {
            auto rect = readFoundationRect(frame, 0);
            if (rect.width <= 0 || rect.height <= 0) {
                writeFoundationRect(frame, {0, 0, 0, 0}, 0);
                return core::Status::ok();
            }
            const double minX = std::floor(rect.x);
            const double minY = std::floor(rect.y);
            const double maxX = std::ceil(rect.x + rect.width);
            const double maxY = std::ceil(rect.y + rect.height);
            writeFoundationRect(frame, {minX, minY, maxX - minX, maxY - minY}, 0);
            return core::Status::ok();
        });
    }
    if (symbol == "NSIntersectionRange") {
        return geometryResult([](auto& frame) {
            const uint64_t loc1 = frame.generalPurpose[0];
            const uint64_t len1 = frame.generalPurpose[1];
            const uint64_t loc2 = frame.generalPurpose[2];
            const uint64_t len2 = frame.generalPurpose[3];
            const uint64_t start = (std::max)(loc1, loc2);
            const uint64_t end1 = loc1 + len1;
            const uint64_t end2 = loc2 + len2;
            const uint64_t end = (std::min)(end1, end2);
            if (start >= end) {
                frame.generalPurpose[0] = 0;
                frame.generalPurpose[1] = 0;
            } else {
                frame.generalPurpose[0] = start;
                frame.generalPurpose[1] = end - start;
            }
            return core::Status::ok();
        });
    }
    if (symbol == "NSUnionRange") {
        return geometryResult([](auto& frame) {
            const uint64_t loc1 = frame.generalPurpose[0];
            const uint64_t len1 = frame.generalPurpose[1];
            const uint64_t loc2 = frame.generalPurpose[2];
            const uint64_t len2 = frame.generalPurpose[3];
            if (len1 == 0) {
                frame.generalPurpose[0] = loc2;
                frame.generalPurpose[1] = len2;
                return core::Status::ok();
            }
            if (len2 == 0) {
                frame.generalPurpose[0] = loc1;
                frame.generalPurpose[1] = len1;
                return core::Status::ok();
            }
            const uint64_t start = (std::min)(loc1, loc2);
            const uint64_t end = (std::max)(loc1 + len1, loc2 + len2);
            frame.generalPurpose[0] = start;
            frame.generalPurpose[1] = end - start;
            return core::Status::ok();
        });
    }
    if (symbol == "NSIntersectionRect") {
        return geometryResult([](auto& frame) {
            const auto a = readFoundationRect(frame, 0);
            const auto b = readFoundationRect(frame, 4);
            const double minX = (std::max)(a.x, b.x);
            const double minY = (std::max)(a.y, b.y);
            const double maxX = (std::min)(a.x + a.width, b.x + b.width);
            const double maxY = (std::min)(a.y + a.height, b.y + b.height);
            if (maxX <= minX || maxY <= minY) {
                writeFoundationRect(frame, {0, 0, 0, 0}, 0);
            } else {
                writeFoundationRect(frame, {minX, minY, maxX - minX, maxY - minY}, 0);
            }
            return core::Status::ok();
        });
    }
    if (symbol == "NSUnionRect") {
        return geometryResult([](auto& frame) {
            const auto a = readFoundationRect(frame, 0);
            const auto b = readFoundationRect(frame, 4);
            if (a.width <= 0 || a.height <= 0) {
                writeFoundationRect(frame, b, 0);
                return core::Status::ok();
            }
            if (b.width <= 0 || b.height <= 0) {
                writeFoundationRect(frame, a, 0);
                return core::Status::ok();
            }
            const double minX = (std::min)(a.x, b.x);
            const double minY = (std::min)(a.y, b.y);
            const double maxX = (std::max)(a.x + a.width, b.x + b.width);
            const double maxY = (std::max)(a.y + a.height, b.y + b.height);
            writeFoundationRect(frame, {minX, minY, maxX - minX, maxY - minY}, 0);
            return core::Status::ok();
        });
    }
    if (symbol == "NSIntersectsRect") {
        return geometryResult([](auto& frame) {
            const auto a = readFoundationRect(frame, 0);
            const auto b = readFoundationRect(frame, 4);
            const bool intersects = a.width > 0 && a.height > 0 &&
                b.width > 0 && b.height > 0 &&
                a.x < b.x + b.width && b.x < a.x + a.width &&
                a.y < b.y + b.height && b.y < a.y + a.height;
            frame.generalPurpose[0] = intersects ? 1U : 0U;
            return core::Status::ok();
        });
    }
    if (symbol == "NSIsEmptyRect") {
        return geometryResult([](auto& frame) {
            const auto rect = readFoundationRect(frame, 0);
            frame.generalPurpose[0] =
                (rect.width <= 0 || rect.height <= 0) ? 1U : 0U;
            return core::Status::ok();
        });
    }
    if (symbol == "NSPointInRect" || symbol == "NSMouseInRect") {
        return geometryResult([symbol](auto& frame) {
            const auto point = readFoundationPoint(frame, 0);
            const auto rect = readFoundationRect(frame, 2);
            const bool inside = rect.width > 0 && rect.height > 0 &&
                point.x >= rect.x && point.x < rect.x + rect.width &&
                point.y >= rect.y && point.y < rect.y + rect.height;
            frame.generalPurpose[0] = inside ? 1U : 0U;
            return core::Status::ok();
        });
    }
    if (symbol == "NSStringFromPoint" || symbol == "NSStringFromSize") {
        return geometryResult([symbol](auto& frame) {
            const auto point = readFoundationPoint(frame, 0);
            const std::string text = symbol == "NSStringFromPoint"
                ? "{" + formatFoundationValue(point.x) + ", " +
                      formatFoundationValue(point.y) + "}"
                : "{" + formatFoundationValue(point.x) + ", " +
                      formatFoundationValue(point.y) + "}";
            frame.generalPurpose[0] = createFoundationString(text);
            return core::Status::ok();
        });
    }
    if (symbol == "NSStringFromRect") {
        return geometryResult([](auto& frame) {
            const auto rect = readFoundationRect(frame, 0);
            const std::string text =
                "{{" + formatFoundationValue(rect.x) + ", " +
                formatFoundationValue(rect.y) + "}, {" +
                formatFoundationValue(rect.width) + ", " +
                formatFoundationValue(rect.height) + "}}";
            frame.generalPurpose[0] = createFoundationString(text);
            return core::Status::ok();
        });
    }
    if (symbol == "NSStringFromRange") {
        return geometryResult([](auto& frame) {
            const std::string text =
                "{" + std::to_string(frame.generalPurpose[0]) + ", " +
                std::to_string(frame.generalPurpose[1]) + "}";
            frame.generalPurpose[0] = createFoundationString(text);
            return core::Status::ok();
        });
    }
    if (symbol == "NSPointFromString" || symbol == "NSRectFromString" ||
        symbol == "NSRangeFromString") {
        return geometryResult([symbol](auto& frame) {
            std::string text;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[0], text);
            if (symbol == "NSPointFromString") {
                double x = 0, y = 0;
                std::sscanf(text.c_str(), " { %lf , %lf }", &x, &y);
                writeFoundationPoint(frame, {x, y}, 0);
            } else if (symbol == "NSRectFromString") {
                double x = 0, y = 0, w = 0, h = 0;
                std::sscanf(text.c_str(), " { { %lf , %lf } , { %lf , %lf } }",
                            &x, &y, &w, &h);
                writeFoundationRect(frame, {x, y, w, h}, 0);
            } else {
                unsigned long long location = 0, length = 0;
                std::sscanf(text.c_str(), " { %llu , %llu }", &location, &length);
                frame.generalPurpose[0] = location;
                frame.generalPurpose[1] = length;
            }
            return core::Status::ok();
        });
    }

    // ---- Foundation C helpers ----------------------------------------------
    if (symbol == "NSStringFromSelector") {
        return geometryResult([](auto& frame) {
            const auto name = objc::selectorName(frame.generalPurpose[0]);
            frame.generalPurpose[0] = createFoundationString(std::string(name));
            return core::Status::ok();
        });
    }
    if (symbol == "NSSelectorFromString") {
        return geometryResult([](auto& frame) {
            std::string name;
            if (!win32FoundationStringValue(frame, frame.generalPurpose[0], name)) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            frame.generalPurpose[0] = objc::internSelector(name);
            return core::Status::ok();
        });
    }
    if (symbol == "NSClassFromString") {
        return geometryResult([](auto& frame) {
            std::string name;
            if (!win32FoundationStringValue(frame, frame.generalPurpose[0], name) ||
                name.empty()) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (void* cls = objc::nativeClass(name); cls != nullptr) {
                frame.generalPurpose[0] = reinterpret_cast<uint64_t>(cls);
                return core::Status::ok();
            }
            const auto addr = objc::classAddress(name);
            frame.generalPurpose[0] = addr.value_or(0);
            return core::Status::ok();
        });
    }
    if (symbol == "NSStringFromProtocol") {
        return geometryResult([](auto& frame) {
            frame.generalPurpose[0] = createFoundationString("");
            return core::Status::ok();
        });
    }
    if (symbol == "NSStringFromClass") {
        // Handled below by the original branch.
    } else if (symbol == "NSFullUserName" || symbol == "NSUserName") {
        return geometryResult([symbol](auto& frame) {
            const char* user = std::getenv("USER");
            if (user == nullptr || *user == '\0') user = std::getenv("USERNAME");
            if (user == nullptr || *user == '\0') user = "mobile";
            frame.generalPurpose[0] = createFoundationString(user);
            return core::Status::ok();
        });
    }
    if (symbol == "NSHomeDirectory" || symbol == "NSOpenStepRootDirectory" ||
        symbol == "NSHomeDirectoryForUser") {
        return geometryResult([symbol](auto& frame) {
            if (symbol == "NSOpenStepRootDirectory") {
                frame.generalPurpose[0] = createFoundationString("/");
                return core::Status::ok();
            }
            std::string requested;
            if (symbol == "NSHomeDirectoryForUser") {
                if (!win32FoundationStringValue(frame, frame.generalPurpose[0], requested))
                    requested.clear();
                const char* user = std::getenv("USERNAME");
                if (user == nullptr) user = "mobile";
                if (!requested.empty() && requested != user &&
                    requested != "mobile" && requested != "root") {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
            }
            frame.generalPurpose[0] = createFoundationString(guestHome());
            return core::Status::ok();
        });
    }
    if (symbol == "NSGetUncaughtExceptionHandler" ||
        symbol == "NSSetUncaughtExceptionHandler") {
        return geometryResult([symbol](auto& frame) {
            std::lock_guard lock(state().mutex);
            if (symbol == "NSSetUncaughtExceptionHandler") {
                state().uncaughtExceptionHandler = frame.generalPurpose[0];
                frame.generalPurpose[0] = 0;
            } else {
                frame.generalPurpose[0] = state().uncaughtExceptionHandler;
            }
            return core::Status::ok();
        });
    }
    if (symbol == "NSAllocateObject") {
        return geometryResult([](auto& frame) {
            const uint64_t classToken = frame.generalPurpose[0];
            void* object = nullptr;
            if (objc::isWindowsHostClass(reinterpret_cast<void*>(classToken))) {
                object = objc::createWindowsHostObject(
                    reinterpret_cast<void*>(classToken));
            } else {
                object = objc::createWindowsGuestObject(classToken);
            }
            frame.generalPurpose[0] = reinterpret_cast<uint64_t>(object);
            return core::Status::ok();
        });
    }
    if (symbol == "NSLoadedClasses") {
        return geometryResult([](auto& frame) {
            frame.generalPurpose[0] = createArray({});
            return core::Status::ok();
        });
    }
    if (symbol == "NSFileTypeForHFSTypeCode") {
        return geometryResult([](auto& frame) {
            const uint32_t code = static_cast<uint32_t>(frame.generalPurpose[0]);
            const char chars[4] = {static_cast<char>((code >> 24) & 0xFF),
                                   static_cast<char>((code >> 16) & 0xFF),
                                   static_cast<char>((code >> 8) & 0xFF),
                                   static_cast<char>(code & 0xFF)};
            bool printable = true;
            for (const char ch : chars) {
                if (ch < 0x20 || ch > 0x7E) { printable = false; break; }
            }
            std::string text;
            if (printable) {
                text = "'";
                text.append(chars, 4);
                text += "'";
            }
            frame.generalPurpose[0] = createFoundationString(text);
            return core::Status::ok();
        });
    }
    if (symbol == "NSDefaultMallocZone") {
        return geometryResult([](auto& frame) {
            frame.generalPurpose[0] = allocateNamedDataBlock("NSDefaultMallocZone", 8);
            return core::Status::ok();
        });
    }
    if (symbol == "NSZoneMalloc") {
        return geometryResult([](auto& frame) {
            const size_t size = static_cast<size_t>(frame.generalPurpose[1]);
            uint64_t address = 0;
            {
                std::lock_guard lock(state().mutex);
                address = allocateDataBlockLocked(size == 0 ? 1 : size);
            }
            frame.generalPurpose[0] = address;
            return core::Status::ok();
        });
    }
    if (symbol == "NSZoneFree") {
        return geometryResult([](auto& frame) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        });
    }
    if (symbol == "__NSDictionaryOfVariableBindings") {
        return geometryResult([](auto& frame) {
            frame.generalPurpose[0] = createDictionary({});
            return core::Status::ok();
        });
    }
    if (symbol == "__NSErrorWithFilePathErrnoAndVariant" ||
        symbol == "__NSMethodExceptionProem") {
        return geometryResult([](auto& frame) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        });
    }

    // ---- Map tables / hash tables ------------------------------------------
    if (symbol == "NSCreateMapTable") {
        return geometryResult([](auto& frame) {
            std::lock_guard lock(state().mutex);
            const uint64_t token = state().nextMapTableToken++;
            state().mapTables.emplace(token, MapTableState{});
            frame.generalPurpose[0] = token;
            return core::Status::ok();
        });
    }
    if (symbol == "NSCountMapTable") {
        return geometryResult([](auto& frame) {
            std::lock_guard lock(state().mutex);
            const auto found = state().mapTables.find(frame.generalPurpose[0]);
            frame.generalPurpose[0] =
                found == state().mapTables.end() ? 0 : found->second.entries.size();
            return core::Status::ok();
        });
    }
    if (symbol == "NSMapGet" || symbol == "NSHashGet") {
        return geometryResult([](auto& frame) {
            const uint64_t tableToken = frame.generalPurpose[0];
            const uint64_t key = frame.generalPurpose[1];
            std::lock_guard lock(state().mutex);
            const auto table = state().mapTables.find(tableToken);
            uint64_t result = 0;
            if (table != state().mapTables.end()) {
                for (const auto& entry : table->second.entries) {
                    if (entry.first == key) { result = entry.second; break; }
                }
            }
            frame.generalPurpose[0] = result;
            return core::Status::ok();
        });
    }
    if (symbol == "NSMapInsert" || symbol == "NSMapInsertKnownAbsent" ||
        symbol == "NSMapInsertIfAbsent" || symbol == "NSHashInsert" ||
        symbol == "NSHashInsertKnownAbsent") {
        return geometryResult([symbol](auto& frame) {
            const uint64_t tableToken = frame.generalPurpose[0];
            const uint64_t key = frame.generalPurpose[1];
            const uint64_t value = symbol.starts_with("NSHash")
                ? key : frame.generalPurpose[2];
            std::lock_guard lock(state().mutex);
            auto& table = state().mapTables[tableToken];
            uint64_t old = 0;
            bool found = false;
            for (auto& entry : table.entries) {
                if (entry.first == key) { old = entry.second; found = true; break; }
            }
            if (!found) {
                table.entries.emplace_back(key, value);
            } else if (symbol == "NSMapInsert" ||
                       symbol == "NSMapInsertKnownAbsent" ||
                       symbol == "NSHashInsert") {
                for (auto& entry : table.entries) {
                    if (entry.first == key) { entry.second = value; break; }
                }
            }
            if (symbol == "NSMapInsertIfAbsent") {
                frame.generalPurpose[0] = found ? old : 0;
            } else {
                frame.generalPurpose[0] = 0;
            }
            return core::Status::ok();
        });
    }
    if (symbol == "NSMapRemove") {
        return geometryResult([](auto& frame) {
            std::lock_guard lock(state().mutex);
            const auto table = state().mapTables.find(frame.generalPurpose[0]);
            if (table != state().mapTables.end()) {
                auto& entries = table->second.entries;
                entries.erase(std::remove_if(entries.begin(), entries.end(),
                    [&](const auto& entry) {
                        return entry.first == frame.generalPurpose[1];
                    }), entries.end());
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        });
    }
    if (symbol == "NSResetMapTable") {
        return geometryResult([](auto& frame) {
            std::lock_guard lock(state().mutex);
            const auto table = state().mapTables.find(frame.generalPurpose[0]);
            if (table != state().mapTables.end()) table->second.entries.clear();
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        });
    }
    if (symbol == "NSAllMapTableKeys") {
        return geometryResult([](auto& frame) {
            std::vector<uint64_t> keys;
            {
                std::lock_guard lock(state().mutex);
                const auto table = state().mapTables.find(frame.generalPurpose[0]);
                if (table != state().mapTables.end()) {
                    for (const auto& entry : table->second.entries)
                        keys.push_back(entry.first);
                }
            }
            frame.generalPurpose[0] = createArray(std::move(keys));
            return core::Status::ok();
        });
    }
    if (symbol == "NSEnumerateMapTable") {
        return geometryResult([](auto& frame) {
            std::lock_guard lock(state().mutex);
            const uint64_t token = state().nextMapEnumeratorToken++;
            state().mapEnumerators.emplace(token,
                MapEnumeratorState{frame.generalPurpose[0], 0});
            frame.generalPurpose[0] = token;
            return core::Status::ok();
        });
    }
    if (symbol == "NSNextMapEnumeratorPair") {
        return geometryResult([](auto& frame) {
            const uint64_t token = frame.generalPurpose[0];
            const uint64_t keyOut = frame.generalPurpose[1];
            const uint64_t valueOut = frame.generalPurpose[2];
            uint64_t key = 0, value = 0;
            bool found = false;
            {
                std::lock_guard lock(state().mutex);
                const auto enumerator = state().mapEnumerators.find(token);
                if (enumerator != state().mapEnumerators.end()) {
                    const auto table = state().mapTables.find(enumerator->second.table);
                    if (table != state().mapTables.end() &&
                        enumerator->second.index < table->second.entries.size()) {
                        const auto& entry =
                            table->second.entries[enumerator->second.index++];
                        key = entry.first;
                        value = entry.second;
                        found = true;
                    }
                }
            }
            if (found) {
                if (keyOut != 0) {
                    auto* out = writableGuestBytes(frame, keyOut, 8);
                    if (out != nullptr) std::memcpy(out, &key, 8);
                }
                if (valueOut != 0) {
                    auto* out = writableGuestBytes(frame, valueOut, 8);
                    if (out != nullptr) std::memcpy(out, &value, 8);
                }
            }
            frame.generalPurpose[0] = found ? 1U : 0U;
            return core::Status::ok();
        });
    }
    if (symbol == "NSEndMapTableEnumeration") {
        return geometryResult([](auto& frame) {
            std::lock_guard lock(state().mutex);
            state().mapEnumerators.erase(frame.generalPurpose[0]);
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        });
    }

    if (symbol != "NSSearchPathForDirectoriesInDomains" &&
        symbol != "NSTemporaryDirectory" &&
        symbol != "NSStringFromClass") {
        handled = false;
        guestAddress = 0;
        return core::Status::ok();
    }

    handled = true;
    if (symbol == "NSStringFromClass") {
        return bindWin32ProviderCall(
            "Foundation", symbolName, bridge,
            [](auto& frame) {
                std::string className;
                if (!objc::windowsRuntimeClassName(frame.generalPurpose[0], className) ||
                    className.empty()) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                frame.generalPurpose[0] = createString(std::move(className));
                return frame.generalPurpose[0] != 0
                    ? core::Status::ok()
                    : core::Status::error(core::StatusCode::InternalError,
                                          "Foundation class-name allocation failed");
            }, guestAddress);
    }
    if (symbol == "NSTemporaryDirectory") {
        return bindWin32ProviderCall(
            "Foundation", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = createString("/tmp/");
                if (frame.generalPurpose[0] == 0) {
                    return core::Status::error(
                        core::StatusCode::InternalError,
                        "Foundation temporary-directory allocation failed");
                }
                return core::Status::ok();
            }, guestAddress);
    }
    return bindWin32ProviderCall(
        "Foundation", symbolName, bridge,
        [](auto& frame) {
            const uint64_t directory = frame.generalPurpose[0];
            const uint64_t domains = frame.generalPurpose[1];
            const bool expandTilde = frame.generalPurpose[2] != 0;
            frame.generalPurpose[0] =
                makeSearchPaths(directory, domains, expandTilde);
            if (frame.generalPurpose[0] == 0) {
                return core::Status::error(
                    core::StatusCode::InternalError,
                    "Foundation search path allocation failed");
            }
            return core::Status::ok();
        }, guestAddress);
}

}  // namespace mosaic::runtime::detail

#endif
