// Mosaic — Foundation object runtime for translated Darwin guests on Win32.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32FoundationRuntime.h"

#if defined(_WIN32)

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <cstdlib>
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

struct State {
    std::mutex mutex;
    alignas(16) std::array<uint8_t, kStringArenaSize> stringArena{};
    size_t stringArenaOffset = 0;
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

uint64_t allocateDataSlot(std::string_view symbol, uint64_t value) {
    auto& slots = dataSlotState();
    std::lock_guard lock(slots.mutex);
    if (const auto existing = slots.slots.find(std::string(symbol));
        existing != slots.slots.end()) {
        return existing->second;
    }
    auto* slot = new (std::nothrow) uint64_t(value);
    if (slot == nullptr) return 0;
    const auto address = reinterpret_cast<uint64_t>(slot);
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
        static const double value = 2000.0;
        guestAddress = reinterpret_cast<uint64_t>(&value);
        return true;
    }
    return false;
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
            value.stringArena.size()};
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
}core::Status bindWin32FoundationFunction(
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
