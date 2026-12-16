// Mosaic — Foundation object runtime for translated Darwin guests on Win32.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32FoundationRuntime.h"

#if defined(_WIN32)

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <mutex>
#include <new>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <mosaic/core/PropertyList.h>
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

constexpr size_t kStringArenaSize = 16U * 1024U * 1024U;
constexpr size_t kDataArenaSize = 4U * 1024U * 1024U;

// Darwin arm64 uses 16 KiB pages. Guests size and align buffers with the
// Foundation page helpers, so report the platform page size even though the
// Win32 allocation granularity is smaller.
constexpr uint64_t kFoundationPageSize = 16U * 1024U;

enum class ObjectKind {
    String,
    Array,
    Set,
    Dictionary,
    MapTable,
    Bundle,
    URL,
    Number,
    Date,
    UserDefaults,
    ProcessInfo,
    Thread,
    FileManager,
    NotificationCenter,
    Generic,
};

struct ObjectPayload {
    ObjectKind kind = ObjectKind::Generic;
    std::string text;
    uint64_t utf8Address = 0;
    std::vector<uint64_t> values;
    std::unordered_map<std::string, uint64_t> keyedValues;
    double scalarValue = 0.0;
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
    void* nsSetClass = nullptr;
    void* nsMutableSetClass = nullptr;
    void* nsDictionaryClass = nullptr;
    void* nsMapTableClass = nullptr;
    void* nsBundleClass = nullptr;
    void* nsURLClass = nullptr;
    void* nsNumberClass = nullptr;
    void* nsUserDefaultsClass = nullptr;
    void* nsProcessInfoClass = nullptr;
    void* nsThreadClass = nullptr;
    void* nsNotificationCenterClass = nullptr;
    void* nsDateClass = nullptr;
    void* nsFileManagerClass = nullptr;
    void* nsConstantStringClass = nullptr;
    uint64_t notificationCenterObject = 0;
    uint64_t fileManagerObject = 0;
    uint64_t standardUserDefaults = 0;
    uint64_t mainBundle = 0;
    std::string bundlePath;
    std::string executablePath;
    std::string bundleIdentifier;
    uint64_t processInfo = 0;
    uint64_t currentThread = 0;
    uint64_t threadDictionary = 0;
    uint64_t processEnvironment = 0;
    uint64_t processNameObject = 0;
    std::string processName = "mosaic";
    std::unordered_map<uint64_t, ObjectPayload> objects;
    std::unordered_map<uint64_t, uint64_t> classNameStrings;
    std::unordered_map<std::string, uint64_t> defaultObjects;
    std::unordered_map<std::string, uint64_t> defaultScalars;
    std::unordered_map<std::string, double> defaultDoubles;
    std::unordered_map<std::string, uint64_t> bundlesByPath;
};

State& state() {
    static State value;
    return value;
}

std::mutex gFoundationGuestCallbackMutex;
Win32FoundationGuestCallback gFoundationGuestCallback;

core::Status invokeFoundationGuestFunction(
    uint64_t function, const std::array<uint64_t, 8>& arguments,
    size_t argumentCount, uint64_t& result) {
    Win32FoundationGuestCallback callback;
    {
        std::lock_guard lock(gFoundationGuestCallbackMutex);
        callback = gFoundationGuestCallback;
    }
    if (!callback) {
        return core::Status::error(
            core::StatusCode::Unsupported,
            "Foundation guest callback invoker is unavailable");
    }
    return callback(function, arguments, argumentCount, result);
}

core::Status invokeFoundationGuestBlock(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t block,
    const std::array<uint64_t, 8>& userArguments, size_t userArgumentCount,
    uint64_t& result) {
    if (block == 0) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "Foundation callback block is null");
    }
    const auto* header = readableGuestBytes(frame, block, 24);
    if (header == nullptr) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Foundation callback block is unmapped");
    }
    uint64_t invoke = 0;
    std::memcpy(&invoke, header + 16, sizeof(invoke));
    if (invoke == 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Foundation callback block has no invoke pointer");
    }
    std::array<uint64_t, 8> arguments{};
    arguments[0] = block;
    for (size_t i = 0; i < userArgumentCount && i + 1 < arguments.size(); ++i) {
        arguments[i + 1] = userArguments[i];
    }
    return invokeFoundationGuestFunction(invoke, arguments, userArgumentCount + 1,
                                         result);
}

struct EnumerationStopSlots {
    std::array<uint64_t, 32> values{};
    size_t next = 0;
    bool registered = false;
};
thread_local EnumerationStopSlots tlsEnumerationStops;

uint64_t* acquireEnumerationStop() {
    auto& slots = tlsEnumerationStops;
    if (!slots.registered) {
        const uint64_t address =
            reinterpret_cast<uint64_t>(slots.values.data());
        const size_t size = sizeof(slots.values);
        exec::registerHostReadableRange(address, size);
        exec::registerHostWritableRange(address, size);
        slots.registered = true;
    }
    if (slots.next >= slots.values.size()) return nullptr;
    uint64_t* slot = &slots.values[slots.next++];
    *slot = 0;
    return slot;
}

void releaseEnumerationStop(uint64_t*) {
    auto& slots = tlsEnumerationStops;
    if (slots.next != 0) --slots.next;
}

std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}

std::string normalizeFoundationPath(std::string path) {
    std::replace(path.begin(), path.end(), '\\', '/');
    return path;
}

core::Status ensureClasses() {
    auto& value = state();
    if (value.nsObjectClass != nullptr && value.nsStringClass != nullptr &&
        value.nsArrayClass != nullptr && value.nsSetClass != nullptr &&
        value.nsMutableSetClass != nullptr && value.nsDictionaryClass != nullptr &&
        value.nsMapTableClass != nullptr && value.nsBundleClass != nullptr &&
        value.nsURLClass != nullptr && value.nsNumberClass != nullptr &&
        value.nsUserDefaultsClass != nullptr && value.nsProcessInfoClass != nullptr &&
        value.nsThreadClass != nullptr &&
        value.nsNotificationCenterClass != nullptr &&
        value.nsDateClass != nullptr && value.nsFileManagerClass != nullptr &&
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
        "NSSet", "NSObject", value.nsSetClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSMutableSet", "NSSet", value.nsMutableSetClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSDictionary", "NSObject", value.nsDictionaryClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSMapTable", "NSObject", value.nsMapTableClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSBundle", "NSObject", value.nsBundleClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSURL", "NSObject", value.nsURLClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSNumber", "NSObject", value.nsNumberClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSUserDefaults", "NSObject", value.nsUserDefaultsClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSThread", "NSObject", value.nsThreadClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSProcessInfo", "NSObject", value.nsProcessInfoClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSNotificationCenter", "NSObject", value.nsNotificationCenterClass);
    if (!status) return status;
    status = win32FoundationPrepareHostClass(
        "NSNotificationCenter", value.nsNotificationCenterClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSDate", "NSObject", value.nsDateClass);
    if (!status) return status;
    return objc::ensureWindowsHostClass(
        "NSFileManager", "NSObject", value.nsFileManagerClass);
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

uint64_t createSet(std::vector<uint64_t> values, bool mutableSet = false) {
    if (!ensureClasses()) return 0;
    void* object = objc::createWindowsHostObject(
        mutableSet ? state().nsMutableSetClass : state().nsSetClass);
    if (object == nullptr) return 0;

    const uint64_t token = reinterpret_cast<uint64_t>(object);
    std::lock_guard lock(state().mutex);
    ObjectPayload payload;
    payload.kind = ObjectKind::Set;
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

uint64_t createMapTable() {
    if (!ensureClasses()) return 0;
    void* object = objc::createWindowsHostObject(state().nsMapTableClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    std::lock_guard lock(state().mutex);
    ObjectPayload payload;
    payload.kind = ObjectKind::MapTable;
    state().objects.emplace(token, std::move(payload));
    state().mapTables.emplace(token, MapTableState{});
    return token;
}

uint64_t createBundleObject(std::string path) {
    if (!ensureClasses()) return 0;
    path = normalizeFoundationPath(std::move(path));
    {
        std::lock_guard lock(state().mutex);
        if (const auto found = state().bundlesByPath.find(path);
            found != state().bundlesByPath.end()) {
            return found->second;
        }
    }
    void* object = objc::createWindowsHostObject(state().nsBundleClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    std::lock_guard lock(state().mutex);
    const auto [entry, inserted] = state().bundlesByPath.emplace(path, token);
    if (!inserted) return entry->second;
    ObjectPayload payload;
    payload.kind = ObjectKind::Bundle;
    payload.text = std::move(path);
    state().objects.emplace(token, std::move(payload));
    return token;
}

std::string bundlePathForImagePath(const std::string& imagePath) {
    const std::string normalized = normalizeFoundationPath(imagePath);
    constexpr std::string_view suffixes[] = {".framework", ".bundle", ".xpc",
                                             ".app"};
    size_t best = std::string::npos;
    size_t bestEnd = 0;
    for (const auto suffix : suffixes) {
        const size_t position = normalized.rfind(suffix);
        if (position != std::string::npos && position + suffix.size() > bestEnd) {
            best = position;
            bestEnd = position + suffix.size();
        }
    }
    if (best == std::string::npos) return normalized;
    return normalized.substr(0, bestEnd);
}

uint64_t createURLObject(std::string path) {
    if (!ensureClasses()) return 0;
    path = normalizeFoundationPath(std::move(path));
    void* object = objc::createWindowsHostObject(state().nsURLClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    std::lock_guard lock(state().mutex);
    ObjectPayload payload;
    payload.kind = ObjectKind::URL;
    payload.text = std::move(path);
    state().objects.emplace(token, std::move(payload));
    return token;
}

uint64_t createNumberObject(std::string text) {
    if (!ensureClasses()) return 0;
    void* object = objc::createWindowsHostObject(state().nsNumberClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    std::lock_guard lock(state().mutex);
    ObjectPayload payload;
    payload.kind = ObjectKind::Number;
    payload.text = std::move(text);
    state().objects.emplace(token, std::move(payload));
    return token;
}

double currentUnixTimeSeconds() {
    return std::chrono::duration<double>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

uint64_t createDateObject(double unixSeconds) {
    if (!ensureClasses()) return 0;
    void* object = objc::createWindowsHostObject(state().nsDateClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    ObjectPayload payload;
    payload.kind = ObjectKind::Date;
    payload.scalarValue = unixSeconds;
    std::lock_guard lock(state().mutex);
    state().objects.emplace(token, std::move(payload));
    return token;
}

uint64_t createFoundationObjectFromPlist(const core::PropertyListValue& value);

uint64_t createFoundationDictionaryFromPlist(
    const core::PropertyListValue::Dictionary& dictionary) {
    std::unordered_map<std::string, uint64_t> values;
    for (const auto& [key, item] : dictionary) {
        const uint64_t converted = createFoundationObjectFromPlist(item);
        if (converted == 0) return 0;
        values.insert_or_assign(key, converted);
    }
    return createDictionary(std::move(values));
}

uint64_t createFoundationObjectFromPlist(const core::PropertyListValue& value) {
    if (const auto* text = value.string()) return createString(*text);
    if (const auto* dictionary = value.dictionary())
        return createFoundationDictionaryFromPlist(*dictionary);
    if (const auto* array = value.array()) {
        std::vector<uint64_t> values;
        values.reserve(array->size());
        for (const auto& item : *array) {
            const uint64_t converted = createFoundationObjectFromPlist(item);
            if (converted == 0) return 0;
            values.push_back(converted);
        }
        return createArray(std::move(values));
    }
    if (const auto* boolean = std::get_if<bool>(&value.storage))
        return createNumberObject(*boolean ? "1" : "0");
    if (const auto* integer = std::get_if<std::int64_t>(&value.storage))
        return createNumberObject(std::to_string(*integer));
    if (const auto* real = std::get_if<double>(&value.storage))
        return createNumberObject(std::to_string(*real));
    return 0;
}

std::string foundationObjectPath(uint64_t token) {
    {
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(token);
            found != state().objects.end()) {
            if (found->second.kind == ObjectKind::URL ||
                found->second.kind == ObjectKind::Bundle ||
                found->second.kind == ObjectKind::String) {
                std::string text = found->second.text;
                if (text.starts_with("file://")) text.erase(0, 7);
                return text;
            }
        }
    }
    return {};
}

uint64_t readFoundationPlistObject(const std::string& path,
                                   bool requireDictionary) {
    std::ifstream stream(std::filesystem::u8path(path), std::ios::binary);
    if (!stream) return 0;
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(stream)),
                               std::istreambuf_iterator<char>());
    if (bytes.empty()) return 0;
    core::PropertyListValue parsed;
    const auto status = core::parseBinaryPropertyList(bytes, parsed);
    if (!status) return 0;
    if (requireDictionary && parsed.dictionary() == nullptr) return 0;
    return createFoundationObjectFromPlist(parsed);
}

uint64_t readFoundationPlistDictionaryValue(const std::string& path,
                                            std::string_view key) {
    std::ifstream stream(std::filesystem::u8path(path), std::ios::binary);
    if (!stream) return 0;
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(stream)),
                               std::istreambuf_iterator<char>());
    if (bytes.empty()) return 0;
    core::PropertyListValue parsed;
    const auto status = core::parseBinaryPropertyList(bytes, parsed);
    if (!status) return 0;
    const auto* dictionary = parsed.dictionary();
    if (dictionary == nullptr) return 0;
    const auto* value = core::propertyListValue(*dictionary, key);
    return value == nullptr ? 0 : createFoundationObjectFromPlist(*value);
}

template <typename ArgReader>
std::string formatFoundationString(
    const exec::AArch64GuestServiceCallFrame& frame,
    const std::string& format, ArgReader readNextArgument) {
    std::string result;
    size_t index = 0;
    while (index < format.size()) {
        const char ch = format[index++];
        if (ch != '%' || index >= format.size()) {
            result.push_back(ch);
            continue;
        }
        if (format[index] == '%') {
            result.push_back('%');
            ++index;
            continue;
        }
        const size_t specStart = index - 1;
        while (index < format.size() &&
               (std::strchr("-+ #0'", format[index]) != nullptr)) {
            ++index;
        }
        while (index < format.size() && format[index] >= '0' &&
               format[index] <= '9') {
            ++index;
        }
        if (index < format.size() && format[index] == '.') {
            ++index;
            while (index < format.size() && format[index] >= '0' &&
                   format[index] <= '9') {
                ++index;
            }
        }
        size_t lengthStart = index;
        while (index < format.size() &&
               (format[index] == 'h' || format[index] == 'l' ||
                format[index] == 'j' || format[index] == 'z' ||
                format[index] == 't' || format[index] == 'L')) {
            ++index;
        }
        const std::string length = format.substr(lengthStart, index - lengthStart);
        if (index >= format.size()) {
            result.append(format, specStart, std::string::npos);
            break;
        }
        const char conversion = format[index++];
        if (conversion == '@') {
            const uint64_t object = readNextArgument();
            std::string text;
            if (object == 0) {
                result += "(null)";
            } else if (win32FoundationStringValue(frame, object, text)) {
                result += text;
            } else {
                result += "(object)";
            }
            continue;
        }
        if (conversion == 's') {
            const uint64_t pointer = readNextArgument();
            std::string text;
            if (pointer != 0 &&
                readGuestCString(frame, pointer, text, "NSString format %s").ok()) {
                result += text;
            } else {
                result += "(null)";
            }
            continue;
        }
        if (conversion == 'c') {
            result.push_back(static_cast<char>(readNextArgument() & 0xffU));
            continue;
        }
        if (conversion == 'd' || conversion == 'i' || conversion == 'u' ||
            conversion == 'x' || conversion == 'X' || conversion == 'o') {
            const uint64_t value = readNextArgument();
            const bool isSigned = conversion == 'd' || conversion == 'i';
            const bool longLong = length == "ll" || length == "l" ||
                                  length == "z" || length == "j" ||
                                  length == "t";
            std::string spec = "%";
            spec.append(format, specStart + 1, lengthStart - specStart - 1);
            if (longLong) spec += "ll";
            spec.push_back(conversion);
            char buffer[128]{};
            if (isSigned) {
                const long long signedValue = longLong
                    ? static_cast<long long>(value)
                    : static_cast<long long>(static_cast<int32_t>(value));
                std::snprintf(buffer, sizeof(buffer), spec.c_str(), signedValue);
            } else {
                const unsigned long long unsignedValue = longLong
                    ? static_cast<unsigned long long>(value)
                    : static_cast<unsigned long long>(static_cast<uint32_t>(value));
                std::snprintf(buffer, sizeof(buffer), spec.c_str(), unsignedValue);
            }
            result += buffer;
            continue;
        }
        if (conversion == 'p') {
            char buffer[64]{};
            std::snprintf(buffer, sizeof(buffer), "0x%llx",
                          static_cast<unsigned long long>(readNextArgument()));
            result += buffer;
            continue;
        }
        if (conversion == 'f' || conversion == 'F' || conversion == 'e' ||
            conversion == 'E' || conversion == 'g' || conversion == 'G' ||
            conversion == 'a' || conversion == 'A') {
            const uint64_t bits = readNextArgument();
            double value = 0.0;
            std::memcpy(&value, &bits, sizeof(value));
            std::string spec = "%";
            spec.append(format, specStart + 1, lengthStart - specStart - 1);
            spec.push_back(conversion);
            char buffer[128]{};
            std::snprintf(buffer, sizeof(buffer), spec.c_str(), value);
            result += buffer;
            continue;
        }
        if (conversion == '@') continue;
        result.push_back('%');
        result.push_back(conversion);
    }
    return result;
}

std::string formatStringWithGuestArgumentList(
    const exec::AArch64GuestServiceCallFrame& frame,
    const std::string& format, uint64_t argumentList) {
    size_t slot = 0;
    return formatFoundationString(frame, format, [&]() {
        uint64_t value = 0;
        if (argumentList == 0 ||
            readableGuestBytes(frame, argumentList + slot * 8U, 8) == nullptr) {
            ++slot;
            return value;
        }
        const auto* bytes = readableGuestBytes(frame, argumentList + slot * 8U, 8);
        std::memcpy(&value, bytes, sizeof(value));
        ++slot;
        return value;
    });
}

std::string formatStringWithGuestStackArguments(
    const exec::AArch64GuestServiceCallFrame& frame,
    const std::string& format, uint64_t stackPointer) {
    size_t slot = 0;
    return formatFoundationString(frame, format, [&]() {
        uint64_t value = 0;
        const uint64_t address = stackPointer + slot * 8U;
        if (stackPointer != 0 &&
            readableGuestBytes(frame, address, 8) != nullptr) {
            const auto* bytes = readableGuestBytes(frame, address, 8);
            std::memcpy(&value, bytes, sizeof(value));
        }
        ++slot;
        return value;
    });
}

std::optional<ObjectKind> classKind(uint64_t token) {
    if (!ensureClasses()) return std::nullopt;
    if (token == reinterpret_cast<uint64_t>(state().nsStringClass))
        return ObjectKind::String;
    if (token == reinterpret_cast<uint64_t>(state().nsArrayClass))
        return ObjectKind::Array;
    if (token == reinterpret_cast<uint64_t>(state().nsSetClass) ||
        token == reinterpret_cast<uint64_t>(state().nsMutableSetClass))
        return ObjectKind::Set;
    if (token == reinterpret_cast<uint64_t>(state().nsDictionaryClass))
        return ObjectKind::Dictionary;
    if (token == reinterpret_cast<uint64_t>(state().nsMapTableClass))
        return ObjectKind::MapTable;
    if (token == reinterpret_cast<uint64_t>(state().nsBundleClass))
        return ObjectKind::Bundle;
    if (token == reinterpret_cast<uint64_t>(state().nsURLClass))
        return ObjectKind::URL;
    if (token == reinterpret_cast<uint64_t>(state().nsNumberClass))
        return ObjectKind::Number;
    if (token == reinterpret_cast<uint64_t>(state().nsUserDefaultsClass))
        return ObjectKind::UserDefaults;
    if (token == reinterpret_cast<uint64_t>(state().nsProcessInfoClass))
        return ObjectKind::ProcessInfo;
    if (token == reinterpret_cast<uint64_t>(state().nsThreadClass))
        return ObjectKind::Thread;
    if (token == reinterpret_cast<uint64_t>(state().nsNotificationCenterClass))
        return ObjectKind::NotificationCenter;
    if (token == reinterpret_cast<uint64_t>(state().nsDateClass))
        return ObjectKind::Date;
    if (token == reinterpret_cast<uint64_t>(state().nsFileManagerClass))
        return ObjectKind::FileManager;
    if (token == reinterpret_cast<uint64_t>(state().nsObjectClass))
        return ObjectKind::Generic;
    std::string className;
    if (objc::windowsRuntimeClassName(token, className)) {
        if (className.find("String") != std::string::npos) return ObjectKind::String;
        if (className.find("Array") != std::string::npos) return ObjectKind::Array;
        if (className == "NSSet" || className == "NSMutableSet" ||
            className == "__NSSetM" || className == "__NSCFSet")
            return ObjectKind::Set;
        if (className.find("Dictionary") != std::string::npos) return ObjectKind::Dictionary;
        if (className == "NSMapTable") return ObjectKind::MapTable;
        if (className == "NSBundle") return ObjectKind::Bundle;
        if (className == "NSURL") return ObjectKind::URL;
        if (className == "NSNumber" || className == "__NSCFNumber" ||
            className == "NSDecimalNumber") return ObjectKind::Number;
        if (className == "NSUserDefaults") return ObjectKind::UserDefaults;
        if (className == "NSProcessInfo") return ObjectKind::ProcessInfo;
        if (className == "NSThread") return ObjectKind::Thread;
        if (className == "NSNotificationCenter")
            return ObjectKind::NotificationCenter;
        if (className == "NSDate") return ObjectKind::Date;
        if (className == "NSFileManager") return ObjectKind::FileManager;
    }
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

uint64_t mainBundleObject() {
    if (!ensureClasses()) return 0;
    {
        std::lock_guard lock(state().mutex);
        if (state().mainBundle != 0) return state().mainBundle;
    }
    std::string path;
    {
        std::lock_guard lock(state().mutex);
        path = state().bundlePath;
    }
    const uint64_t token = createBundleObject(std::move(path));
    if (token == 0) return 0;
    std::lock_guard lock(state().mutex);
    if (state().mainBundle == 0) state().mainBundle = token;
    return state().mainBundle;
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

uint64_t fileManagerObject() {
    if (!ensureClasses()) return 0;
    {
        std::lock_guard lock(state().mutex);
        if (state().fileManagerObject != 0) return state().fileManagerObject;
    }
    void* object = objc::createWindowsHostObject(state().nsFileManagerClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    std::lock_guard lock(state().mutex);
    if (state().fileManagerObject == 0) {
        state().fileManagerObject = token;
        state().objects.emplace(token, ObjectPayload{ObjectKind::FileManager});
        return token;
    }
    return state().fileManagerObject;
}

uint64_t notificationCenterObject() {
    if (!ensureClasses()) return 0;
    {
        std::lock_guard lock(state().mutex);
        if (state().notificationCenterObject != 0) {
            return state().notificationCenterObject;
        }
    }
    void* object = objc::createWindowsHostObject(
        state().nsNotificationCenterClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    std::lock_guard lock(state().mutex);
    if (state().notificationCenterObject == 0) {
        state().notificationCenterObject = token;
        state().objects.emplace(token, ObjectPayload{ObjectKind::Generic});
        return token;
    }
    return state().notificationCenterObject;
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

uint64_t currentThreadObject() {
    if (!ensureClasses()) return 0;
    {
        std::lock_guard lock(state().mutex);
        if (state().currentThread != 0) return state().currentThread;
    }
    void* object = objc::createWindowsHostObject(state().nsThreadClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    std::lock_guard lock(state().mutex);
    if (state().currentThread == 0) {
        state().currentThread = token;
        state().objects.emplace(token, ObjectPayload{ObjectKind::Thread});
        return token;
    }
    return state().currentThread;
}

uint64_t threadDictionaryObject() {
    if (!ensureClasses()) return 0;
    {
        std::lock_guard lock(state().mutex);
        if (state().threadDictionary != 0) return state().threadDictionary;
    }
    const uint64_t token = createDictionary({});
    if (token == 0) return 0;
    std::lock_guard lock(state().mutex);
    if (state().threadDictionary == 0) state().threadDictionary = token;
    return state().threadDictionary;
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
    if (kind == ObjectKind::String &&
        (selector == "stringWithUTF8String:" ||
         selector == "stringWithCString:encoding:" ||
         selector == "stringWithCString:")) {
        std::string text;
        auto status = readGuestCString(frame, frame.generalPurpose[2], text,
                                       "NSString UTF-8 input");
        if (!status) return status;
        frame.generalPurpose[0] = createString(std::move(text));
        return core::Status::ok();
    }
    if (kind == ObjectKind::String && selector == "string") {
        frame.generalPurpose[0] = createString({});
        return core::Status::ok();
    }
    if (kind == ObjectKind::String && selector == "stringWithFormat:") {
        std::string format;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[2], format);
        frame.generalPurpose[0] = createString(formatStringWithGuestStackArguments(
            frame, format, frame.stackPointer));
        return core::Status::ok();
    }
    if (kind == ObjectKind::Array &&
        (selector == "array" || selector == "arrayWithCapacity:")) {
        frame.generalPurpose[0] = createArray({});
        return core::Status::ok();
    }
    if (kind == ObjectKind::Array && selector == "arrayWithObject:") {
        frame.generalPurpose[0] = createArray({frame.generalPurpose[2]});
        return core::Status::ok();
    }
    if (kind == ObjectKind::Array && selector == "arrayWithArray:") {
        std::vector<uint64_t> values;
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(frame.generalPurpose[2]);
                found != state().objects.end() && found->second.kind == ObjectKind::Array) {
                values = found->second.values;
            }
        }
        frame.generalPurpose[0] = createArray(std::move(values));
        return core::Status::ok();
    }
    if (kind == ObjectKind::Set &&
        (selector == "set" || selector == "setWithCapacity:")) {
        frame.generalPurpose[0] = createSet({});
        return core::Status::ok();
    }
    if (kind == ObjectKind::Set && selector == "setWithObject:") {
        frame.generalPurpose[0] = createSet({frame.generalPurpose[2]});
        return core::Status::ok();
    }
    if (kind == ObjectKind::Set &&
        (selector == "setWithArray:" || selector == "setWithSet:")) {
        std::vector<uint64_t> values;
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(frame.generalPurpose[2]);
                found != state().objects.end() &&
                (found->second.kind == ObjectKind::Array ||
                 found->second.kind == ObjectKind::Set)) {
                values = found->second.values;
            }
        }
        frame.generalPurpose[0] = createSet(std::move(values));
        return core::Status::ok();
    }
    if (kind == ObjectKind::Dictionary &&
        selector == "dictionaryWithObject:forKey:") {
        std::string key;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[3], key);
        std::unordered_map<std::string, uint64_t> values;
        if (!key.empty()) values.emplace(std::move(key), frame.generalPurpose[2]);
        frame.generalPurpose[0] = createDictionary(std::move(values));
        return core::Status::ok();
    }
    if (kind == ObjectKind::Dictionary &&
        selector == "dictionaryWithObjects:forKeys:count:") {
        const uint64_t objectsAddress = frame.generalPurpose[2];
        const uint64_t keysAddress = frame.generalPurpose[3];
        const uint64_t count = frame.generalPurpose[4];
        std::unordered_map<std::string, uint64_t> values;
        if (count <= (1ULL << 20) && objectsAddress != 0 && keysAddress != 0) {
            const auto* objectBytes = readableGuestBytes(
                frame, objectsAddress, static_cast<size_t>(count * sizeof(uint64_t)));
            const auto* keyBytes = readableGuestBytes(
                frame, keysAddress, static_cast<size_t>(count * sizeof(uint64_t)));
            if (objectBytes != nullptr && keyBytes != nullptr) {
                for (uint64_t index = 0; index < count; ++index) {
                    uint64_t keyToken = 0;
                    uint64_t valueToken = 0;
                    std::memcpy(&keyToken, keyBytes + index * sizeof(uint64_t),
                                sizeof(keyToken));
                    std::memcpy(&valueToken, objectBytes + index * sizeof(uint64_t),
                                sizeof(valueToken));
                    std::string key;
                    if (win32FoundationStringValue(frame, keyToken, key)) {
                        values.insert_or_assign(std::move(key), valueToken);
                    }
                }
            }
        }
        frame.generalPurpose[0] = createDictionary(std::move(values));
        return core::Status::ok();
    }
    if (kind == ObjectKind::Dictionary &&
        (selector == "dictionary" || selector == "dictionaryWithCapacity:" ||
         selector == "dictionaryWithDictionary:" ||
         selector == "dictionaryWithContentsOfURL:" ||
         selector == "dictionaryWithContentsOfURL:error:" ||
         selector == "dictionaryWithContentsOfFile:" ||
         selector == "dictionaryWithContentsOfFile:error:")) {
        std::unordered_map<std::string, uint64_t> values;
        if (selector == "dictionaryWithDictionary:") {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(frame.generalPurpose[2]);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::Dictionary) {
                values = found->second.keyedValues;
            }
        }
        if (selector == "dictionaryWithContentsOfURL:error:" ||
            selector == "dictionaryWithContentsOfFile:error:" ||
            selector == "dictionaryWithContentsOfURL:" ||
            selector == "dictionaryWithContentsOfFile:") {
            const std::string path = foundationObjectPath(frame.generalPurpose[2]);
            const uint64_t parsed = path.empty()
                ? 0 : readFoundationPlistObject(path, true);
            if (selector == "dictionaryWithContentsOfURL:error:" ||
                selector == "dictionaryWithContentsOfFile:error:") {
                const uint64_t errorPointer = frame.generalPurpose[3];
                if (errorPointer != 0 && parsed != 0) {
                    const uint64_t zero = 0;
                    auto* out = writableGuestBytes(frame, errorPointer, sizeof(zero));
                    if (out != nullptr) std::memcpy(out, &zero, sizeof(zero));
                }
            }
            frame.generalPurpose[0] = parsed;
            return core::Status::ok();
        }
        frame.generalPurpose[0] = createDictionary(std::move(values));
        return core::Status::ok();
    }
    if (kind == ObjectKind::MapTable &&
        (selector == "strongToStrongObjectsMapTable" ||
         selector == "weakToStrongObjectsMapTable" ||
         selector == "strongToWeakObjectsMapTable" ||
         selector == "mapTableWithKeyOptions:valueOptions:")) {
        frame.generalPurpose[0] = createMapTable();
        return frame.generalPurpose[0] != 0
            ? core::Status::ok()
            : core::Status::error(core::StatusCode::InternalError,
                                  "NSMapTable allocation failed");
    }
    if (kind == ObjectKind::Bundle && selector == "mainBundle") {
        frame.generalPurpose[0] = mainBundleObject();
        return frame.generalPurpose[0] != 0
            ? core::Status::ok()
            : core::Status::error(core::StatusCode::InternalError,
                                  "NSBundle allocation failed");
    }
    if (kind == ObjectKind::Bundle && selector == "bundleForClass:") {
        std::string imagePath;
        if (objc::windowsClassImagePath(frame.generalPurpose[2], imagePath)) {
            frame.generalPurpose[0] =
                createBundleObject(bundlePathForImagePath(imagePath));
        } else {
            frame.generalPurpose[0] = mainBundleObject();
        }
        return frame.generalPurpose[0] != 0
            ? core::Status::ok()
            : core::Status::error(core::StatusCode::InternalError,
                                  "NSBundle allocation failed");
    }
    if (kind == ObjectKind::Bundle && selector == "bundleWithIdentifier:") {
        std::string identifier;
        std::string mainIdentifier;
        {
            std::lock_guard lock(state().mutex);
            mainIdentifier = state().bundleIdentifier;
        }
        if (win32FoundationStringValue(frame, frame.generalPurpose[2],
                                       identifier) &&
            !identifier.empty() && identifier == mainIdentifier) {
            frame.generalPurpose[0] = mainBundleObject();
        } else {
            frame.generalPurpose[0] = 0;
        }
        return core::Status::ok();
    }
    if (kind == ObjectKind::Bundle && selector == "bundleWithPath:") {
        std::string path;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[2], path);
        frame.generalPurpose[0] = createBundleObject(std::move(path));
        return core::Status::ok();
    }
    if (kind == ObjectKind::URL &&
        (selector == "fileURLWithPath:" ||
         selector == "fileURLWithPath:isDirectory:" ||
         selector == "URLWithString:" ||
         selector == "URLWithString:relativeToURL:")) {
        std::string path;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[2], path);
        if (path.starts_with("file://")) path.erase(0, 7);
        frame.generalPurpose[0] = createURLObject(std::move(path));
        return core::Status::ok();
    }
    if (kind == ObjectKind::Date) {
        constexpr double kReferenceDateUnix = 978307200.0;
        const auto readVector = [&frame]() {
            double value = 0.0;
            std::memcpy(&value, &frame.vectors[0][0], sizeof(value));
            return value;
        };
        if (selector == "date") {
            frame.generalPurpose[0] = createDateObject(currentUnixTimeSeconds());
            return core::Status::ok();
        }
        if (selector == "dateWithTimeIntervalSinceNow:") {
            frame.generalPurpose[0] =
                createDateObject(currentUnixTimeSeconds() + readVector());
            return core::Status::ok();
        }
        if (selector == "dateWithTimeIntervalSince1970:") {
            frame.generalPurpose[0] = createDateObject(readVector());
            return core::Status::ok();
        }
        if (selector == "dateWithTimeIntervalSinceReferenceDate:") {
            frame.generalPurpose[0] =
                createDateObject(kReferenceDateUnix + readVector());
            return core::Status::ok();
        }
        if (selector == "distantPast") {
            frame.generalPurpose[0] = createDateObject(-62135769600.0);
            return core::Status::ok();
        }
        if (selector == "distantFuture") {
            frame.generalPurpose[0] = createDateObject(64092384000.0);
            return core::Status::ok();
        }
    }
    if (kind == ObjectKind::Number) {
        if (selector == "numberWithBool:") {
            frame.generalPurpose[0] =
                createNumberObject(frame.generalPurpose[2] != 0 ? "1" : "0");
            return core::Status::ok();
        }
        if (selector == "numberWithInt:" || selector == "numberWithInteger:" ||
            selector == "numberWithLong:" || selector == "numberWithLongLong:" ||
            selector == "numberWithShort:" || selector == "numberWithChar:" ||
            selector == "numberWithUnsignedInteger:" ||
            selector == "numberWithUnsignedInt:" ||
            selector == "numberWithUnsignedLong:" ||
            selector == "numberWithUnsignedLongLong:") {
            frame.generalPurpose[0] = createNumberObject(
                std::to_string(static_cast<int64_t>(frame.generalPurpose[2])));
            return core::Status::ok();
        }
        if (selector == "numberWithDouble:" || selector == "numberWithFloat:") {
            double value = 0.0;
            std::memcpy(&value, &frame.vectors[0][0], sizeof(double));
            if (selector == "numberWithFloat:") {
                const float narrowed = static_cast<float>(value);
                value = narrowed;
            }
            frame.generalPurpose[0] = createNumberObject(std::to_string(value));
            return core::Status::ok();
        }
    }
    if (kind == ObjectKind::String && selector == "stringWithString:") {
        std::string text;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[2], text);
        frame.generalPurpose[0] = createString(std::move(text));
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
    if (kind == ObjectKind::Thread &&
        (selector == "currentThread" || selector == "mainThread")) {
        frame.generalPurpose[0] = currentThreadObject();
        if (frame.generalPurpose[0] == 0) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "NSThread singleton allocation failed");
        }
        return core::Status::ok();
    }
    if (kind == ObjectKind::Thread &&
        (selector == "isMainThread" || selector == "isMultiThreaded")) {
        frame.generalPurpose[0] = 1;
        return core::Status::ok();
    }
    if (kind == ObjectKind::FileManager &&
        (selector == "defaultManager" || selector == "fileManager")) {
        frame.generalPurpose[0] = fileManagerObject();
        if (frame.generalPurpose[0] == 0) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "NSFileManager singleton allocation failed");
        }
        return core::Status::ok();
    }
    if (kind == ObjectKind::NotificationCenter &&
        selector == "defaultCenter") {
        frame.generalPurpose[0] = notificationCenterObject();
        if (frame.generalPurpose[0] == 0) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "NSNotificationCenter singleton allocation failed");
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
    if (selector == "_fastCStringContents:") {
        uint64_t result = object.utf8Address;
        if (result != 0 && frame.generalPurpose[2] != 0) {
            const auto* terminator = readableGuestBytes(
                frame, result + object.text.size(), 1);
            if (terminator == nullptr || *terminator != 0) result = 0;
        }
        frame.generalPurpose[0] = result;
        return core::Status::ok();
    }
    if (selector == "cStringUsingEncoding:") {
        const uint64_t encoding = frame.generalPurpose[2];
        // NSASCIIStringEncoding (1), NSUTF8StringEncoding (4), and the
        // default C-string encodings share the UTF-8 arena representation.
        frame.generalPurpose[0] =
            (encoding == 1 || encoding == 4) ? object.utf8Address : 0;
        return core::Status::ok();
    }
    if (selector == "getFileSystemRepresentation:maxLength:") {
        const uint64_t destination = frame.generalPurpose[2];
        const size_t capacity = static_cast<size_t>(frame.generalPurpose[3]);
        if (destination == 0 || capacity <= object.text.size() ||
            capacity > (1U << 20)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        auto* out = writableGuestBytes(frame, destination, capacity);
        if (out == nullptr) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (!object.text.empty()) {
            std::memcpy(out, object.text.data(), object.text.size());
        }
        out[object.text.size()] = 0;
        frame.generalPurpose[0] = 1;
        return core::Status::ok();
    }
    if (selector == "getCString:maxLength:encoding:") {
        const uint64_t destination = frame.generalPurpose[2];
        const size_t capacity = static_cast<size_t>(frame.generalPurpose[3]);
        const uint64_t encoding = frame.generalPurpose[4];
        if ((encoding != 1 && encoding != 4) || capacity <= object.text.size() ||
            capacity > (1U << 20)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        auto* out = writableGuestBytes(frame, destination, capacity);
        if (out == nullptr) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (!object.text.empty()) {
            std::memcpy(out, object.text.data(), object.text.size());
        }
        out[object.text.size()] = 0;
        frame.generalPurpose[0] = 1;
        return core::Status::ok();
    }
    if (selector == "length" || selector == "lengthOfBytesUsingEncoding:") {
        frame.generalPurpose[0] = object.text.size();
        return core::Status::ok();
    }
    if (selector == "initWithFormat:arguments:") {
        std::string format;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[2], format);
        frame.generalPurpose[0] = createString(formatStringWithGuestArgumentList(
            frame, format, frame.generalPurpose[3]));
        return core::Status::ok();
    }
    if (selector == "initWithFormat:" || selector == "initWithString:") {
        if (selector == "initWithString:") {
            std::string text;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], text);
            frame.generalPurpose[0] = createString(std::move(text));
            return core::Status::ok();
        }
        std::string format;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[2], format);
        frame.generalPurpose[0] = createString(formatStringWithGuestStackArguments(
            frame, format, frame.stackPointer));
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
    if (selector == "copy" || selector == "copyWithZone:") {
        frame.generalPurpose[0] = frame.generalPurpose[0];
        return core::Status::ok();
    }
    if (selector == "mutableCopy" || selector == "mutableCopyWithZone:") {
        frame.generalPurpose[0] = createString(object.text);
        return core::Status::ok();
    }
    auto argumentString = [&](size_t index, std::string& out) {
        return win32FoundationStringValue(frame, frame.generalPurpose[index], out);
    };
    if (selector == "stringByAppendingString:") {
        std::string other;
        (void)argumentString(2, other);
        frame.generalPurpose[0] = createString(object.text + other);
        return core::Status::ok();
    }
    if (selector == "stringByAppendingPathComponent:" ||
        selector == "stringByAppendingPathExtension:") {
        std::string other;
        (void)argumentString(2, other);
        std::string result = object.text;
        if (selector == "stringByAppendingPathComponent:") {
            if (!result.empty() && result.back() != '/' &&
                result.back() != '\\' && !other.empty()) {
                result += '/';
            }
            result += other;
        } else if (!other.empty()) {
            if (!result.empty() && result.back() != '.') result += '.';
            result += other;
        }
        frame.generalPurpose[0] = createString(std::move(result));
        return core::Status::ok();
    }
    if (selector == "lastPathComponent" || selector == "pathExtension" ||
        selector == "stringByDeletingLastPathComponent" ||
        selector == "stringByDeletingPathExtension") {
        std::string result;
        const size_t slash = object.text.find_last_of("/\\");
        const size_t nameStart = slash == std::string::npos ? 0 : slash + 1;
        if (selector == "lastPathComponent") {
            result = object.text.substr(nameStart);
        } else if (selector == "stringByDeletingLastPathComponent") {
            if (slash == std::string::npos) {
                result.clear();
            } else if (slash == 0) {
                result = "/";
            } else if (slash == 2 && object.text.size() >= 2 &&
                       object.text[1] == ':') {
                result = object.text.substr(0, 3);
            } else {
                result = object.text.substr(0, slash);
            }
        } else {
            const size_t dot = object.text.find_last_of('.');
            if (dot != std::string::npos && dot >= nameStart) {
                result = selector == "pathExtension"
                    ? object.text.substr(dot + 1)
                    : object.text.substr(0, dot);
            } else if (selector == "pathExtension") {
                result.clear();
            } else {
                result = object.text;
            }
        }
        frame.generalPurpose[0] = createString(std::move(result));
        return core::Status::ok();
    }
    if (selector == "stringByExpandingTildeInPath") {
        std::string result = object.text;
        if (!result.empty() && result.front() == '~' &&
            (result.size() == 1 || result[1] == '/')) {
            result = guestHome() + result.substr(1);
        }
        frame.generalPurpose[0] = createString(std::move(result));
        return core::Status::ok();
    }
    if (selector == "stringByStandardizingPath" ||
        selector == "stringByResolvingSymlinksInPath") {
        frame.generalPurpose[0] =
            createString(normalizeFoundationPath(object.text));
        return core::Status::ok();
    }
    if (selector == "isAbsolutePath") {
        const bool absolute = !object.text.empty() &&
            (object.text.front() == '/' ||
             (object.text.size() >= 3 &&
              ((object.text[0] >= 'A' && object.text[0] <= 'Z') ||
               (object.text[0] >= 'a' && object.text[0] <= 'z')) &&
              object.text[1] == ':' &&
              (object.text[2] == '/' || object.text[2] == '\\')));
        frame.generalPurpose[0] = absolute ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "hasPrefix:" || selector == "hasSuffix:" ||
        selector == "containsString:") {
        std::string other;
        (void)argumentString(2, other);
        bool match = false;
        if (selector == "hasPrefix:") {
            match = object.text.size() >= other.size() &&
                    object.text.compare(0, other.size(), other) == 0;
        } else if (selector == "hasSuffix:") {
            match = object.text.size() >= other.size() &&
                    object.text.compare(object.text.size() - other.size(),
                                        other.size(), other) == 0;
        } else {
            match = object.text.find(other) != std::string::npos;
        }
        frame.generalPurpose[0] = match ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "substringFromIndex:" || selector == "substringToIndex:") {
        const size_t index = static_cast<size_t>(frame.generalPurpose[2]);
        std::string result;
        if (selector == "substringFromIndex:") {
            if (index < object.text.size()) result = object.text.substr(index);
        } else {
            result = object.text.substr(0, std::min(index, object.text.size()));
        }
        frame.generalPurpose[0] = createString(std::move(result));
        return core::Status::ok();
    }
    if (selector == "substringWithRange:") {
        const size_t location = static_cast<size_t>(frame.generalPurpose[2]);
        const size_t length = static_cast<size_t>(frame.generalPurpose[3]);
        std::string result;
        if (location <= object.text.size()) {
            result = object.text.substr(
                location, std::min(length, object.text.size() - location));
        }
        frame.generalPurpose[0] = createString(std::move(result));
        return core::Status::ok();
    }
    if (selector == "rangeOfString:") {
        std::string other;
        (void)argumentString(2, other);
        const size_t found = object.text.find(other);
        frame.generalPurpose[0] = found == std::string::npos
            ? ~uint64_t{0} : static_cast<uint64_t>(found);
        frame.generalPurpose[1] = found == std::string::npos ? 0U
                                                            : static_cast<uint64_t>(other.size());
        return core::Status::ok();
    }
    if (selector == "lowercaseString" || selector == "uppercaseString") {
        std::string result = object.text;
        for (char& ch : result) {
            const unsigned char uch = static_cast<unsigned char>(ch);
            if (selector == "lowercaseString" && uch >= 'A' && uch <= 'Z') {
                ch = static_cast<char>(uch - 'A' + 'a');
            } else if (selector == "uppercaseString" && uch >= 'a' && uch <= 'z') {
                ch = static_cast<char>(uch - 'a' + 'A');
            }
        }
        frame.generalPurpose[0] = createString(std::move(result));
        return core::Status::ok();
    }
    if (selector == "componentsSeparatedByString:") {
        std::string separator;
        (void)argumentString(2, separator);
        std::vector<uint64_t> components;
        if (separator.empty()) {
            components.push_back(createString(object.text));
        } else {
            size_t start = 0;
            while (true) {
                const size_t separatorIndex = object.text.find(separator, start);
                const size_t end = separatorIndex == std::string::npos
                    ? object.text.size() : separatorIndex;
                components.push_back(createString(object.text.substr(start, end - start)));
                if (separatorIndex == std::string::npos) break;
                start = separatorIndex + separator.size();
            }
        }
        frame.generalPurpose[0] = createArray(std::move(components));
        return core::Status::ok();
    }
    if (selector == "pathComponents") {
        std::vector<uint64_t> components;
        size_t start = 0;
        if (!object.text.empty() && object.text.front() == '/') {
            components.push_back(createString("/"));
            while (start < object.text.size() && object.text[start] == '/') ++start;
        }
        while (start < object.text.size()) {
            const size_t slash = object.text.find('/', start);
            const size_t end = slash == std::string::npos ? object.text.size() : slash;
            if (end > start) {
                components.push_back(createString(object.text.substr(start, end - start)));
            }
            if (slash == std::string::npos) break;
            start = slash + 1;
        }
        frame.generalPurpose[0] = createArray(std::move(components));
        return core::Status::ok();
    }
    if (selector == "stringByReplacingOccurrencesOfString:withString:") {
        std::string target, replacement;
        (void)argumentString(2, target);
        (void)argumentString(3, replacement);
        std::string result = object.text;
        if (!target.empty()) {
            size_t position = 0;
            while ((position = result.find(target, position)) != std::string::npos) {
                result.replace(position, target.size(), replacement);
                position += replacement.size();
            }
        }
        frame.generalPurpose[0] = createString(std::move(result));
        return core::Status::ok();
    }
    if (selector == "stringByAppendingFormat:") {
        std::string format;
        (void)argumentString(2, format);
        frame.generalPurpose[0] = createString(
            object.text + formatStringWithGuestStackArguments(frame, format, frame.stackPointer));
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchFastEnumeration(
    exec::AArch64GuestServiceCallFrame& frame,
    const std::vector<uint64_t>& values) {
    const uint64_t stateAddress = frame.generalPurpose[2];
    const uint64_t objectsAddress = frame.generalPurpose[3];
    const uint64_t capacity = frame.generalPurpose[4];
    auto* state = writableGuestBytes(frame, stateAddress, 64);
    if (state == nullptr) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "NSFastEnumerationState is not writable");
    }
    uint64_t index = 0;
    std::memcpy(&index, state, sizeof(index));
    const uint64_t remaining = index < values.size()
        ? static_cast<uint64_t>(values.size()) - index : 0;
    const uint64_t count = std::min(remaining, capacity);
    if (count != 0) {
        auto* destination = writableGuestBytes(
            frame, objectsAddress, static_cast<size_t>(count) * sizeof(uint64_t));
        if (destination == nullptr) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "NSFastEnumeration objects buffer is not writable");
        }
        std::memcpy(destination, values.data() + static_cast<size_t>(index),
                    static_cast<size_t>(count) * sizeof(uint64_t));
    }
    index += count;
    const uint64_t itemsPointer = count == 0 ? 0 : objectsAddress;
    const uint64_t mutationsPointer = stateAddress + 24;
    std::memcpy(state, &index, sizeof(index));
    std::memcpy(state + 8, &itemsPointer, sizeof(itemsPointer));
    std::memcpy(state + 16, &mutationsPointer, sizeof(mutationsPointer));
    frame.generalPurpose[0] = count;
    return core::Status::ok();
}

core::Status dispatchArrayMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object,
    std::string_view selector,
    bool& handled) {
    handled = true;
    if (selector == "init" || selector == "initWithCapacity:") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "countByEnumeratingWithState:objects:count:") {
        return dispatchFastEnumeration(frame, object.values);
    }
    if (selector == "enumerateObjectsUsingBlock:" ||
        selector == "enumerateObjectsWithOptions:usingBlock:") {
        const uint64_t block = selector == "enumerateObjectsUsingBlock:"
            ? frame.generalPurpose[2] : frame.generalPurpose[3];
        uint64_t* stop = acquireEnumerationStop();
        if (stop == nullptr) {
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "NSArray enumeration nesting is too deep");
        }
        struct StopGuard {
            uint64_t* slot;
            ~StopGuard() { releaseEnumerationStop(slot); }
        } guard{stop};
        const std::vector<uint64_t> values = object.values;
        for (size_t index = 0; index < values.size(); ++index) {
            std::array<uint64_t, 8> arguments{};
            arguments[0] = values[index];
            arguments[1] = index;
            arguments[2] = reinterpret_cast<uint64_t>(stop);
            uint64_t ignored = 0;
            const auto status = invokeFoundationGuestBlock(
                frame, block, arguments, 3, ignored);
            if (!status) return status;
            if (*stop != 0) break;
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "initWithArray:") {
        std::lock_guard lock(state().mutex);
        const auto other = state().objects.find(frame.generalPurpose[2]);
        if (other != state().objects.end() &&
            other->second.kind == ObjectKind::Array) {
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::Array) {
                found->second.values = other->second.values;
            }
        }
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "copy" || selector == "copyWithZone:") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "mutableCopy" || selector == "mutableCopyWithZone:") {
        frame.generalPurpose[0] = createArray(object.values);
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
    if (selector == "addObject:") {
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Array) {
            found->second.values.push_back(frame.generalPurpose[2]);
        }
        return core::Status::ok();
    }
    if (selector == "addObjectsFromArray:") {
        std::lock_guard lock(state().mutex);
        const auto other = state().objects.find(frame.generalPurpose[2]);
        if (other != state().objects.end() && other->second.kind == ObjectKind::Array) {
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end() && found->second.kind == ObjectKind::Array) {
                found->second.values.insert(found->second.values.end(),
                                            other->second.values.begin(),
                                            other->second.values.end());
            }
        }
        return core::Status::ok();
    }
    if (selector == "insertObject:atIndex:") {
        const uint64_t value = frame.generalPurpose[2];
        const size_t index = static_cast<size_t>(frame.generalPurpose[3]);
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Array) {
            auto& values = found->second.values;
            if (index <= values.size()) values.insert(values.begin() + static_cast<ptrdiff_t>(index), value);
        }
        return core::Status::ok();
    }
    if (selector == "replaceObjectAtIndex:withObject:") {
        const size_t index = static_cast<size_t>(frame.generalPurpose[2]);
        const uint64_t value = frame.generalPurpose[3];
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Array) {
            auto& values = found->second.values;
            if (index < values.size()) values[index] = value;
        }
        return core::Status::ok();
    }
    if (selector == "setObject:atIndexedSubscript:") {
        const uint64_t value = frame.generalPurpose[2];
        const size_t index = static_cast<size_t>(frame.generalPurpose[3]);
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Array) {
            auto& values = found->second.values;
            if (index < values.size()) values[index] = value;
            else if (index == values.size()) values.push_back(value);
        }
        return core::Status::ok();
    }
    if (selector == "removeObjectAtIndex:") {
        const size_t index = static_cast<size_t>(frame.generalPurpose[2]);
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Array) {
            auto& values = found->second.values;
            if (index < values.size()) values.erase(values.begin() + static_cast<ptrdiff_t>(index));
        }
        return core::Status::ok();
    }
    if (selector == "removeLastObject") {
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Array) {
            if (!found->second.values.empty()) found->second.values.pop_back();
        }
        return core::Status::ok();
    }
    if (selector == "removeAllObjects") {
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Array) {
            found->second.values.clear();
        }
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

bool foundationObjectsEqual(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t left,
    uint64_t right) {
    if (left == right) return true;
    std::string leftText;
    std::string rightText;
    if (win32FoundationStringValue(frame, left, leftText) &&
        win32FoundationStringValue(frame, right, rightText)) {
        return leftText == rightText;
    }
    return false;
}

core::Status dispatchSetMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init" || selector == "initWithCapacity:" ||
        selector == "initWithSet:" || selector == "initWithArray:") {
        if (selector != "init" && selector != "initWithCapacity:") {
            std::lock_guard lock(state().mutex);
            if (const auto other = state().objects.find(frame.generalPurpose[2]);
                other != state().objects.end() &&
                (other->second.kind == ObjectKind::Set ||
                 other->second.kind == ObjectKind::Array)) {
                if (const auto found = state().objects.find(receiver);
                    found != state().objects.end() &&
                    found->second.kind == ObjectKind::Set) {
                    found->second.values = other->second.values;
                }
            }
        }
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "countByEnumeratingWithState:objects:count:") {
        return dispatchFastEnumeration(frame, object.values);
    }
    if (selector == "copy" || selector == "copyWithZone:") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "mutableCopy" || selector == "mutableCopyWithZone:") {
        frame.generalPurpose[0] = createSet(object.values, true);
        return core::Status::ok();
    }
    if (selector == "count") {
        frame.generalPurpose[0] = object.values.size();
        return core::Status::ok();
    }
    if (selector == "allObjects") {
        frame.generalPurpose[0] = createArray(object.values);
        return core::Status::ok();
    }
    if (selector == "anyObject") {
        frame.generalPurpose[0] = object.values.empty() ? 0 : object.values.front();
        return core::Status::ok();
    }
    if (selector == "containsObject:" || selector == "contains:") {
        const uint64_t candidate = frame.generalPurpose[2];
        bool found = false;
        for (const uint64_t value : object.values) {
            if (foundationObjectsEqual(frame, value, candidate)) {
                found = true;
                break;
            }
        }
        frame.generalPurpose[0] = found ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "member:") {
        const uint64_t candidate = frame.generalPurpose[2];
        uint64_t found = 0;
        for (const uint64_t value : object.values) {
            if (foundationObjectsEqual(frame, value, candidate)) {
                found = value;
                break;
            }
        }
        frame.generalPurpose[0] = found;
        return core::Status::ok();
    }
    if (selector == "isEqualToSet:" || selector == "isEqual:") {
        std::vector<uint64_t> other;
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(frame.generalPurpose[2]);
                found != state().objects.end() &&
                (found->second.kind == ObjectKind::Set ||
                 found->second.kind == ObjectKind::Array)) {
                other = found->second.values;
            }
        }
        bool equal = other.size() == object.values.size();
        if (equal) {
            for (const uint64_t value : object.values) {
                bool matched = false;
                for (const uint64_t candidate : other) {
                    if (foundationObjectsEqual(frame, value, candidate)) {
                        matched = true;
                        break;
                    }
                }
                if (!matched) {
                    equal = false;
                    break;
                }
            }
        }
        frame.generalPurpose[0] = equal ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "addObject:") {
        const uint64_t value = frame.generalPurpose[2];
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Set) {
            auto& values = found->second.values;
            bool present = false;
            for (const uint64_t existing : values) {
                if (existing == value) {
                    present = true;
                    break;
                }
            }
            if (!present) values.push_back(value);
        }
        return core::Status::ok();
    }
    if (selector == "addObjectsFromArray:") {
        std::lock_guard lock(state().mutex);
        const auto other = state().objects.find(frame.generalPurpose[2]);
        if (other != state().objects.end() && other->second.kind == ObjectKind::Array) {
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end() && found->second.kind == ObjectKind::Set) {
                for (const uint64_t value : other->second.values) {
                    bool present = false;
                    for (const uint64_t existing : found->second.values) {
                        if (existing == value) {
                            present = true;
                            break;
                        }
                    }
                    if (!present) found->second.values.push_back(value);
                }
            }
        }
        return core::Status::ok();
    }
    if (selector == "unionSet:") {
        std::lock_guard lock(state().mutex);
        const auto other = state().objects.find(frame.generalPurpose[2]);
        if (other != state().objects.end() && other->second.kind == ObjectKind::Set) {
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end() && found->second.kind == ObjectKind::Set) {
                for (const uint64_t value : other->second.values) {
                    bool present = false;
                    for (const uint64_t existing : found->second.values) {
                        if (existing == value) {
                            present = true;
                            break;
                        }
                    }
                    if (!present) found->second.values.push_back(value);
                }
            }
        }
        return core::Status::ok();
    }
    if (selector == "removeObject:" || selector == "minusSet:") {
        std::vector<uint64_t> removed;
        if (selector == "removeObject:") {
            removed.push_back(frame.generalPurpose[2]);
        } else {
            std::lock_guard lock(state().mutex);
            if (const auto other = state().objects.find(frame.generalPurpose[2]);
                other != state().objects.end() && other->second.kind == ObjectKind::Set) {
                removed = other->second.values;
            }
        }
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Set) {
            auto& values = found->second.values;
            values.erase(std::remove_if(values.begin(), values.end(),
                [&](uint64_t value) {
                    if (selector == "removeObject:") {
                        return foundationObjectsEqual(frame, value, removed.front());
                    }
                    for (const uint64_t candidate : removed) {
                        if (value == candidate) return true;
                    }
                    return false;
                }), values.end());
        }
        return core::Status::ok();
    }
    if (selector == "removeAllObjects") {
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Set) {
            found->second.values.clear();
        }
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchDictionaryMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init" || selector == "initWithCapacity:") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "countByEnumeratingWithState:objects:count:") {
        std::vector<uint64_t> keys;
        keys.reserve(object.keyedValues.size());
        for (const auto& [key, value] : object.keyedValues) {
            (void)value;
            const uint64_t keyString = createString(key);
            if (keyString != 0) keys.push_back(keyString);
        }
        return dispatchFastEnumeration(frame, keys);
    }
    if (selector == "initWithDictionary:") {
        std::lock_guard lock(state().mutex);
        const auto other = state().objects.find(frame.generalPurpose[2]);
        if (other != state().objects.end() &&
            other->second.kind == ObjectKind::Dictionary) {
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::Dictionary) {
                found->second.keyedValues = other->second.keyedValues;
            }
        }
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "copy" || selector == "copyWithZone:") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "mutableCopy" || selector == "mutableCopyWithZone:") {
        frame.generalPurpose[0] = createDictionary(object.keyedValues);
        return core::Status::ok();
    }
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
    if (selector == "allValues") {
        std::vector<uint64_t> values;
        values.reserve(object.keyedValues.size());
        for (const auto& [key, value] : object.keyedValues) {
            (void)key;
            values.push_back(value);
        }
        frame.generalPurpose[0] = createArray(std::move(values));
        return core::Status::ok();
    }
    if (selector == "setObject:forKey:" || selector == "setValue:forKey:") {
        std::string key;
        if (!win32FoundationStringValue(frame, frame.generalPurpose[3], key)) {
            return core::Status::ok();
        }
        const uint64_t value = frame.generalPurpose[2];
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Dictionary) {
            if (value == 0) found->second.keyedValues.erase(key);
            else found->second.keyedValues.insert_or_assign(key, value);
        }
        return core::Status::ok();
    }
    if (selector == "removeObjectForKey:") {
        std::string key;
        if (!win32FoundationStringValue(frame, frame.generalPurpose[2], key)) {
            return core::Status::ok();
        }
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Dictionary) {
            found->second.keyedValues.erase(key);
        }
        return core::Status::ok();
    }
    if (selector == "removeAllObjects") {
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Dictionary) {
            found->second.keyedValues.clear();
        }
        return core::Status::ok();
    }
    if (selector == "addEntriesFromDictionary:" || selector == "setDictionary:") {
        std::lock_guard lock(state().mutex);
        const auto other = state().objects.find(frame.generalPurpose[2]);
        if (other != state().objects.end() && other->second.kind == ObjectKind::Dictionary) {
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end() && found->second.kind == ObjectKind::Dictionary) {
                if (selector == "setDictionary:") found->second.keyedValues.clear();
                for (const auto& [key, value] : other->second.keyedValues) {
                    found->second.keyedValues.insert_or_assign(key, value);
                }
            }
        }
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchBundleMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init" || selector == "description") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "bundlePath") {
        frame.generalPurpose[0] = createString(object.text);
        return core::Status::ok();
    }
    if (selector == "bundleURL" || selector == "resourceURL" ||
        selector == "executableURL" || selector == "builtInPlugInsURL" ||
        selector == "privateFrameworksURL" || selector == "sharedFrameworksURL" ||
        selector == "sharedSupportURL") {
        std::filesystem::path path(object.text);
        if (selector == "resourceURL") {
            path = path / "Contents" / "Resources";
            std::error_code error;
            if (!std::filesystem::exists(path, error)) path = std::filesystem::path(object.text) / "Resources";
        } else if (selector == "executableURL") {
            std::string executable;
            {
                std::lock_guard lock(state().mutex);
                if (object.text == state().bundlePath) executable = state().executablePath;
            }
            path = executable.empty()
                ? path / "Contents" / "MacOS" / path.stem()
                : std::filesystem::path(executable);
        } else if (selector == "builtInPlugInsURL") {
            path = path / "Contents" / "PlugIns";
        } else if (selector == "privateFrameworksURL") {
            path = path / "Contents" / "Frameworks";
        } else if (selector == "sharedFrameworksURL") {
            path = path / "Contents" / "SharedFrameworks";
        } else if (selector == "sharedSupportURL") {
            path = path / "Contents" / "SharedSupport";
        }
        frame.generalPurpose[0] = createURLObject(path.generic_string());
        return core::Status::ok();
    }
    if (selector == "resourcePath") {
        std::filesystem::path path(object.text);
        std::filesystem::path resources = path / "Contents" / "Resources";
        std::error_code error;
        if (!std::filesystem::exists(resources, error)) {
            resources = path / "Resources";
        }
        frame.generalPurpose[0] = createString(resources.generic_string());
        return core::Status::ok();
    }
    if (selector == "executablePath") {
        std::string executable;
        {
            std::lock_guard lock(state().mutex);
            if (object.text == state().bundlePath) executable = state().executablePath;
        }
        if (executable.empty()) {
            const std::filesystem::path path(object.text);
            executable = (path / "Contents" / "MacOS" / path.stem()).generic_string();
        }
        frame.generalPurpose[0] = createString(std::move(executable));
        return core::Status::ok();
    }
    if (selector == "bundleIdentifier") {
        std::string identifier;
        {
            std::lock_guard lock(state().mutex);
            if (object.text == state().bundlePath) identifier = state().bundleIdentifier;
        }
        if (identifier.empty()) {
            std::filesystem::path plist(object.text);
            std::filesystem::path candidate = plist / "Contents" / "Info.plist";
            std::error_code error;
            if (!std::filesystem::exists(candidate, error)) {
                candidate = plist / "Resources" / "Info.plist";
            }
            if (!std::filesystem::exists(candidate, error)) {
                candidate = plist / "Versions" / "A" / "Resources" / "Info.plist";
            }
            if (std::filesystem::exists(candidate, error)) {
                const uint64_t token =
                    readFoundationPlistDictionaryValue(candidate.string(),
                                                       "CFBundleIdentifier");
                (void)win32FoundationStringValue(frame, token, identifier);
            }
        }
        frame.generalPurpose[0] = identifier.empty()
            ? 0 : createString(std::move(identifier));
        return core::Status::ok();
    }
    if (selector == "infoDictionary") {
        std::filesystem::path plist(object.text);
        std::filesystem::path candidate = plist / "Contents" / "Info.plist";
        std::error_code error;
        if (!std::filesystem::exists(candidate, error)) candidate = plist / "Info.plist";
        const uint64_t dictionary = readFoundationPlistObject(candidate.string(), true);
        frame.generalPurpose[0] = dictionary != 0 ? dictionary : createDictionary({});
        return core::Status::ok();
    }
    if (selector == "objectForInfoDictionaryKey:") {
        std::string key;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[2], key);
        std::filesystem::path plist(object.text);
        std::filesystem::path candidate = plist / "Contents" / "Info.plist";
        std::error_code error;
        if (!std::filesystem::exists(candidate, error)) candidate = plist / "Info.plist";
        frame.generalPurpose[0] =
            key.empty() ? 0 : readFoundationPlistDictionaryValue(candidate.string(), key);
        return core::Status::ok();
    }
    if (selector == "pathForResource:ofType:" ||
        selector == "pathForResource:ofType:inDirectory:") {
        std::string name;
        std::string type;
        std::string directory;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[2], name);
        if (frame.generalPurpose[3] != 0) {
            (void)win32FoundationStringValue(frame, frame.generalPurpose[3], type);
        }
        if (selector == "pathForResource:ofType:inDirectory:" &&
            frame.generalPurpose[4] != 0) {
            (void)win32FoundationStringValue(frame, frame.generalPurpose[4], directory);
        }
        std::filesystem::path root(object.text);
        std::filesystem::path resources = root / "Contents" / "Resources";
        std::error_code error;
        if (!std::filesystem::exists(resources, error)) {
            resources = root / "Resources";
        }
        if (!directory.empty()) resources /= directory;
        std::string filename = name;
        if (!type.empty()) {
            if (type.front() == '.') filename += type;
            else filename += "." + type;
        }
        std::filesystem::path candidate = resources / filename;
        if (!name.empty() && !std::filesystem::exists(candidate, error)) {
            candidate = root / filename;
        }
        frame.generalPurpose[0] =
            (!name.empty() && std::filesystem::exists(candidate, error))
            ? createString(candidate.generic_string()) : 0;
        return core::Status::ok();
    }
    if (selector == "localizedStringForKey:value:table:") {
        frame.generalPurpose[0] = frame.generalPurpose[3] != 0
            ? frame.generalPurpose[3] : frame.generalPurpose[2];
        return core::Status::ok();
    }
    if (selector == "URLForResource:withExtension:" ||
        selector == "URLForResource:withExtension:subdirectory:") {
        std::string name;
        std::string type;
        std::string directory;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[2], name);
        if (frame.generalPurpose[3] != 0) {
            (void)win32FoundationStringValue(frame, frame.generalPurpose[3], type);
        }
        if (selector == "URLForResource:withExtension:subdirectory:" &&
            frame.generalPurpose[4] != 0) {
            (void)win32FoundationStringValue(frame, frame.generalPurpose[4], directory);
        }
        std::filesystem::path root(object.text);
        std::filesystem::path resources = root / "Contents" / "Resources";
        std::error_code error;
        if (!std::filesystem::exists(resources, error)) resources = root / "Resources";
        if (!directory.empty()) resources /= directory;
        std::string filename = name;
        if (!type.empty()) {
            if (type.front() == '.') filename += type;
            else filename += "." + type;
        }
        std::filesystem::path candidate = resources / filename;
        if (!name.empty() && !std::filesystem::exists(candidate, error)) {
            candidate = root / filename;
        }
        frame.generalPurpose[0] =
            (!name.empty() && std::filesystem::exists(candidate, error))
            ? createURLObject(candidate.generic_string()) : 0;
        return core::Status::ok();
    }
    if (selector == "load" || selector == "isLoaded") {
        frame.generalPurpose[0] = 1;
        return core::Status::ok();
    }
    if (selector == "principalClass") {
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "developmentRegion") {
        frame.generalPurpose[0] = createString("en");
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchNumberMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init" || selector == "copy" || selector == "copyWithZone:" ||
        selector == "retain" || selector == "autorelease") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "boolValue") {
        const bool truthy = object.text == "1" || object.text == "true" ||
            object.text == "YES" ||
            std::strtod(object.text.c_str(), nullptr) != 0.0;
        frame.generalPurpose[0] = truthy ? 1 : 0;
        return core::Status::ok();
    }
    if (selector == "integerValue" || selector == "intValue" ||
        selector == "longValue" || selector == "longLongValue" ||
        selector == "shortValue" || selector == "charValue" ||
        selector == "unsignedIntegerValue" ||
        selector == "unsignedIntValue" || selector == "unsignedLongValue" ||
        selector == "unsignedLongLongValue") {
        if (object.text == "1" || object.text == "0") {
            frame.generalPurpose[0] = object.text == "1" ? 1U : 0U;
        } else {
            const double number = std::strtod(object.text.c_str(), nullptr);
            frame.generalPurpose[0] = static_cast<uint64_t>(
                static_cast<int64_t>(number));
        }
        return core::Status::ok();
    }
    if (selector == "doubleValue" || selector == "floatValue") {
        double value = std::strtod(object.text.c_str(), nullptr);
        if (selector == "floatValue") value = static_cast<float>(value);
        std::memcpy(&frame.vectors[0][0], &value, sizeof(double));
        return core::Status::ok();
    }
    if (selector == "stringValue" || selector == "description") {
        frame.generalPurpose[0] = createString(object.text);
        return core::Status::ok();
    }
    if (selector == "isEqual:" || selector == "isEqualToNumber:") {
        std::string other;
        const uint64_t otherToken = frame.generalPurpose[2];
        bool equal = false;
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(otherToken);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::Number) {
                other = found->second.text;
                equal = other == object.text ||
                    std::strtod(other.c_str(), nullptr) ==
                        std::strtod(object.text.c_str(), nullptr);
            }
        }
        frame.generalPurpose[0] = equal ? 1 : 0;
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchDateMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = true;
    constexpr double kReferenceDateUnix = 978307200.0;
    const auto readVector = [&frame]() {
        double value = 0.0;
        std::memcpy(&value, &frame.vectors[0][0], sizeof(value));
        return value;
    };
    const auto writeVector = [&frame](double value) {
        std::memcpy(&frame.vectors[0][0], &value, sizeof(value));
        frame.vectors[0][1] = 0;
    };
    const auto otherDateValue = [&](uint64_t otherToken, double& out) {
        std::lock_guard lock(state().mutex);
        const auto found = state().objects.find(otherToken);
        if (found == state().objects.end() ||
            found->second.kind != ObjectKind::Date) return false;
        out = found->second.scalarValue;
        return true;
    };
    const auto setDateValue = [&](double value) {
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() &&
            found->second.kind == ObjectKind::Date) {
            found->second.scalarValue = value;
        }
    };
    if (selector == "init") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "initWithTimeIntervalSince1970:") {
        setDateValue(readVector());
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "initWithTimeIntervalSinceReferenceDate:") {
        setDateValue(kReferenceDateUnix + readVector());
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "initWithTimeIntervalSinceNow:") {
        setDateValue(currentUnixTimeSeconds() + readVector());
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "copy" || selector == "copyWithZone:" ||
        selector == "retain" || selector == "autorelease") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "timeIntervalSince1970") {
        writeVector(object.scalarValue);
        return core::Status::ok();
    }
    if (selector == "timeIntervalSinceReferenceDate") {
        writeVector(object.scalarValue - kReferenceDateUnix);
        return core::Status::ok();
    }
    if (selector == "timeIntervalSinceNow") {
        writeVector(object.scalarValue - currentUnixTimeSeconds());
        return core::Status::ok();
    }
    if (selector == "timeIntervalSinceDate:") {
        double other = currentUnixTimeSeconds();
        if (otherDateValue(frame.generalPurpose[2], other)) {
            writeVector(object.scalarValue - other);
        } else {
            writeVector(0.0);
        }
        return core::Status::ok();
    }
    if (selector == "compare:" || selector == "isEqualToDate:" ||
        selector == "isEqual:") {
        double other = 0.0;
        const bool valid = otherDateValue(frame.generalPurpose[2], other);
        if (selector == "compare:") {
            int64_t comparison = 0;
            if (valid) {
                comparison = object.scalarValue < other ? -1
                           : object.scalarValue > other ? 1 : 0;
            }
            frame.generalPurpose[0] = static_cast<uint64_t>(comparison);
        } else {
            frame.generalPurpose[0] = valid && object.scalarValue == other ? 1U : 0U;
        }
        return core::Status::ok();
    }
    if (selector == "earlierDate:" || selector == "laterDate:") {
        double other = 0.0;
        if (!otherDateValue(frame.generalPurpose[2], other)) {
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        const bool chooseOther = selector == "earlierDate:"
            ? other < object.scalarValue
            : other > object.scalarValue;
        frame.generalPurpose[0] = chooseOther ? frame.generalPurpose[2] : receiver;
        return core::Status::ok();
    }
    if (selector == "description") {
        char buffer[64]{};
        std::snprintf(buffer, sizeof(buffer), "%.6f", object.scalarValue);
        frame.generalPurpose[0] = createString(buffer);
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchFileManagerMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    const auto pathFromToken = [&frame](uint64_t token) {
        std::string text;
        if (win32FoundationStringValue(frame, token, text)) {
            return normalizeFoundationPath(std::move(text));
        }
        return normalizeFoundationPath(foundationObjectPath(token));
    };
    const auto clearError = [&frame](uint64_t errorPointer) {
        if (errorPointer != 0) {
            const uint64_t zero = 0;
            if (auto* out = writableGuestBytes(frame, errorPointer, sizeof(zero));
                out != nullptr) {
                std::memcpy(out, &zero, sizeof(zero));
            }
        }
    };
    if (selector == "fileExistsAtPath:") {
        const std::string path = pathFromToken(frame.generalPurpose[2]);
        std::error_code error;
        const bool exists = !path.empty() &&
            std::filesystem::exists(std::filesystem::path(path), error);
        frame.generalPurpose[0] = exists ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "fileExistsAtPath:isDirectory:") {
        const std::string path = pathFromToken(frame.generalPurpose[2]);
        std::error_code error;
        const auto status = !path.empty()
            ? std::filesystem::status(std::filesystem::path(path), error)
            : std::filesystem::file_status{};
        const bool exists = !error && std::filesystem::exists(status);
        const bool directory = exists && std::filesystem::is_directory(status);
        if (const uint64_t outPointer = frame.generalPurpose[3]; outPointer != 0) {
            if (auto* out = writableGuestBytes(frame, outPointer, 1);
                out != nullptr) {
                *out = directory ? 1U : 0U;
            }
        }
        frame.generalPurpose[0] = exists ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "isReadableFileAtPath:" ||
        selector == "isWritableFileAtPath:" ||
        selector == "isDeletableFileAtPath:") {
        const std::string path = pathFromToken(frame.generalPurpose[2]);
        std::error_code error;
        const bool exists = !path.empty() &&
            std::filesystem::exists(std::filesystem::path(path), error);
        frame.generalPurpose[0] = exists ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "contentsOfDirectoryAtPath:error:") {
        const std::string path = pathFromToken(frame.generalPurpose[2]);
        clearError(frame.generalPurpose[3]);
        std::error_code error;
        std::vector<uint64_t> names;
        if (!path.empty()) {
            std::filesystem::directory_iterator iterator(
                std::filesystem::path(path), error);
            if (!error) {
                for (const auto end = std::filesystem::directory_iterator();
                     iterator != end; iterator.increment(error)) {
                    if (error) break;
                    const std::string name =
                        iterator->path().filename().generic_string();
                    const uint64_t token = createString(name);
                    if (token == 0) break;
                    names.push_back(token);
                }
            }
        }
        frame.generalPurpose[0] =
            error ? 0 : createArray(std::move(names));
        return core::Status::ok();
    }
    if (selector == "removeItemAtPath:error:") {
        const std::string path = pathFromToken(frame.generalPurpose[2]);
        clearError(frame.generalPurpose[3]);
        std::error_code error;
        const bool removed = !path.empty() &&
            std::filesystem::remove_all(std::filesystem::path(path), error) > 0;
        frame.generalPurpose[0] = removed && !error ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "createDirectoryAtPath:withIntermediateDirectories:attributes:error:") {
        const std::string path = pathFromToken(frame.generalPurpose[2]);
        const bool intermediate = frame.generalPurpose[3] != 0;
        clearError(frame.generalPurpose[5]);
        std::error_code error;
        bool created = false;
        if (!path.empty()) {
            created = intermediate
                ? std::filesystem::create_directories(std::filesystem::path(path), error)
                : std::filesystem::create_directory(std::filesystem::path(path), error);
        }
        frame.generalPurpose[0] = created && !error ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "contentsOfDirectoryAtURL:includingPropertiesForKeys:options:error:") {
        const std::string urlPath = foundationObjectPath(frame.generalPurpose[2]);
        clearError(frame.generalPurpose[6]);
        if (urlPath.empty()) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        std::error_code error;
        std::vector<uint64_t> urls;
        std::filesystem::directory_iterator iterator(
            std::filesystem::path(normalizeFoundationPath(urlPath)), error);
        if (!error) {
            for (const auto end = std::filesystem::directory_iterator();
                 iterator != end; iterator.increment(error)) {
                if (error) break;
                const uint64_t token = createURLObject(
                    iterator->path().generic_string());
                if (token == 0) break;
                urls.push_back(token);
            }
        }
        frame.generalPurpose[0] =
            error ? 0 : createArray(std::move(urls));
        return core::Status::ok();
    }
    if (selector == "currentDirectoryPath") {
        std::error_code error;
        const auto current = std::filesystem::current_path(error);
        frame.generalPurpose[0] = error
            ? createString("/")
            : createString(normalizeFoundationPath(current.generic_string()));
        return core::Status::ok();
    }
    if (selector == "changeCurrentDirectoryPath:") {
        const std::string path = pathFromToken(frame.generalPurpose[2]);
        std::error_code error;
        if (!path.empty()) std::filesystem::current_path(
            std::filesystem::path(path), error);
        frame.generalPurpose[0] = !error ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "destinationOfSymbolicLinkAtPath:error:") {
        const std::string path = pathFromToken(frame.generalPurpose[2]);
        clearError(frame.generalPurpose[3]);
        std::error_code error;
        if (!path.empty()) {
            const auto target = std::filesystem::read_symlink(
                std::filesystem::path(path), error);
            if (!error) {
                frame.generalPurpose[0] =
                    createString(normalizeFoundationPath(target.generic_string()));
                return core::Status::ok();
            }
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchURLMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init" || selector == "copy" || selector == "copyWithZone:") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "path" || selector == "relativePath" ||
        selector == "description" || selector == "absoluteString") {
        std::string text = object.text;
        if (selector == "absoluteString" &&
            !text.starts_with("file://") && !text.empty() &&
            (text.front() == '/' || (text.size() > 1 && text[1] == ':'))) {
            text = "file://" + text;
        }
        frame.generalPurpose[0] = createString(std::move(text));
        return core::Status::ok();
    }
    if (selector == "isFileURL") {
        const bool file = !object.text.empty() &&
            (object.text.front() == '/' ||
             (object.text.size() > 1 && object.text[1] == ':'));
        frame.generalPurpose[0] = file ? 1 : 0;
        return core::Status::ok();
    }
    if (selector == "lastPathComponent") {
        frame.generalPurpose[0] = createString(
            std::filesystem::path(object.text).filename().generic_string());
        return core::Status::ok();
    }
    if (selector == "pathExtension") {
        frame.generalPurpose[0] = createString(
            std::filesystem::path(object.text).extension().string().erase(0, 1));
        return core::Status::ok();
    }
    if (selector == "URLByAppendingPathComponent:" ||
        selector == "URLByAppendingPathComponent:isDirectory:" ||
        selector == "URLByAppendingPathExtension:") {
        std::string component;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[2], component);
        std::filesystem::path path(object.text);
        if (selector == "URLByAppendingPathExtension:") path += "." + component;
        else path /= component;
        frame.generalPurpose[0] = createURLObject(path.generic_string());
        return core::Status::ok();
    }
    if (selector == "URLByDeletingLastPathComponent" ||
        selector == "URLByDeletingPathExtension") {
        std::filesystem::path path(object.text);
        if (selector == "URLByDeletingLastPathComponent") path = path.parent_path();
        else path = path.replace_extension();
        frame.generalPurpose[0] = createURLObject(path.generic_string());
        return core::Status::ok();
    }
    if (selector == "standardizedFileURL" || selector == "standardizedURL") {
        std::filesystem::path path(object.text);
        frame.generalPurpose[0] = createURLObject(path.lexically_normal().generic_string());
        return core::Status::ok();
    }
    if (selector == "checkResourceIsReachableAndReturnError:") {
        std::error_code error;
        const bool exists = !object.text.empty() &&
            std::filesystem::exists(std::filesystem::path(object.text), error);
        frame.generalPurpose[0] = exists ? 1 : 0;
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchMapTableMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init" || selector == "initWithKeyOptions:valueOptions:capacity:") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "count") {
        std::lock_guard lock(state().mutex);
        const auto table = state().mapTables.find(receiver);
        frame.generalPurpose[0] = table == state().mapTables.end()
            ? 0 : table->second.entries.size();
        return core::Status::ok();
    }
    if (selector == "objectForKey:") {
        const uint64_t key = frame.generalPurpose[2];
        std::lock_guard lock(state().mutex);
        uint64_t value = 0;
        const auto table = state().mapTables.find(receiver);
        if (table != state().mapTables.end()) {
            for (const auto& entry : table->second.entries) {
                if (entry.first == key) { value = entry.second; break; }
            }
        }
        frame.generalPurpose[0] = value;
        return core::Status::ok();
    }
    if (selector == "setObject:forKey:") {
        const uint64_t value = frame.generalPurpose[2];
        const uint64_t key = frame.generalPurpose[3];
        std::lock_guard lock(state().mutex);
        auto& entries = state().mapTables[receiver].entries;
        const auto found = std::find_if(entries.begin(), entries.end(),
            [&](const auto& entry) { return entry.first == key; });
        if (value == 0) {
            if (found != entries.end()) entries.erase(found);
        } else if (found != entries.end()) {
            found->second = value;
        } else {
            entries.emplace_back(key, value);
        }
        return core::Status::ok();
    }
    if (selector == "removeObjectForKey:") {
        const uint64_t key = frame.generalPurpose[2];
        std::lock_guard lock(state().mutex);
        auto& entries = state().mapTables[receiver].entries;
        entries.erase(std::remove_if(entries.begin(), entries.end(),
            [&](const auto& entry) { return entry.first == key; }),
            entries.end());
        return core::Status::ok();
    }
    if (selector == "removeAllObjects") {
        std::lock_guard lock(state().mutex);
        state().mapTables[receiver].entries.clear();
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
    if (selector == "operatingSystemVersionString") {
        frame.generalPurpose[0] = createString("Version 26.0 (Build 27C)");
        return core::Status::ok();
    }
    if (selector == "systemUptime") {
        const double seconds = std::chrono::duration<double>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        std::memcpy(&frame.vectors[0][0], &seconds, sizeof(seconds));
        return core::Status::ok();
    }
    if (selector == "processorCount" || selector == "activeProcessorCount") {
        const unsigned count = std::thread::hardware_concurrency();
        frame.generalPurpose[0] = count == 0 ? 4U : count;
        return core::Status::ok();
    }
    if (selector == "physicalMemory") {
        frame.generalPurpose[0] = 16ULL * 1024ULL * 1024ULL * 1024ULL;
        return core::Status::ok();
    }
    if (selector == "processIdentifier") {
        frame.generalPurpose[0] = 1;
        return core::Status::ok();
    }
    if (selector == "hostName" || selector == "globallyUniqueString") {
        frame.generalPurpose[0] = createString(
            selector == "hostName" ? "localhost" : "Mosaic-1");
        return core::Status::ok();
    }
    if (selector == "arguments") {
        frame.generalPurpose[0] = createArray({processNameObject()});
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchThreadMessage(
    exec::AArch64GuestServiceCallFrame& frame, std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init") return core::Status::ok();
    if (selector == "threadDictionary") {
        frame.generalPurpose[0] = threadDictionaryObject();
        if (frame.generalPurpose[0] == 0) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "NSThread threadDictionary allocation failed");
        }
        return core::Status::ok();
    }
    if (selector == "isMainThread") {
        frame.generalPurpose[0] = 1;
        return core::Status::ok();
    }
    if (selector == "name") {
        frame.generalPurpose[0] = processNameObject();
        return core::Status::ok();
    }
    if (selector == "description" || selector == "debugDescription") {
        frame.generalPurpose[0] = processNameObject();
        if (frame.generalPurpose[0] == 0) {
            frame.generalPurpose[0] = createString("NSThread");
        }
        return core::Status::ok();
    }
    if (selector == "setName:") {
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
    if (selector == "registerDefaults:") {
        const uint64_t dictionaryToken = frame.generalPurpose[2];
        if (dictionaryToken == 0) return core::Status::ok();
        std::lock_guard lock(state().mutex);
        const auto dictionary = state().objects.find(dictionaryToken);
        if (dictionary == state().objects.end() ||
            dictionary->second.kind != ObjectKind::Dictionary) {
            return core::Status::ok();
        }
        const auto values = dictionary->second.keyedValues;
        for (const auto& [registeredKey, value] : values) {
            if (state().defaultObjects.contains(registeredKey) ||
                state().defaultScalars.contains(registeredKey) ||
                state().defaultDoubles.contains(registeredKey)) {
                continue;
            }
            state().defaultObjects.insert_or_assign(registeredKey, value);
        }
        return core::Status::ok();
    }

    std::string key;
    if (selector == "objectForKey:" || selector == "stringForKey:" ||
        selector == "arrayForKey:" || selector == "dictionaryForKey:" ||
        selector == "boolForKey:" || selector == "integerForKey:" ||
        selector == "doubleForKey:" || selector == "floatForKey:" ||
        selector == "removeObjectForKey:") {
        if (!defaultsKey(frame, frame.generalPurpose[2], key)) {
            frame.generalPurpose[0] = 0;
            if (selector == "doubleForKey:" || selector == "floatForKey:") {
                double zero = 0.0;
                std::memcpy(&frame.vectors[0][0], &zero, sizeof(zero));
                frame.vectors[0][1] = 0;
            }
            return core::Status::ok();
        }
        std::lock_guard lock(state().mutex);
        if (selector == "removeObjectForKey:") {
            state().defaultObjects.erase(key);
            state().defaultScalars.erase(key);
            state().defaultDoubles.erase(key);
            return core::Status::ok();
        }
        if (selector == "objectForKey:" || selector == "stringForKey:" ||
            selector == "arrayForKey:" || selector == "dictionaryForKey:") {
            const auto found = state().defaultObjects.find(key);
            frame.generalPurpose[0] = found == state().defaultObjects.end() ? 0 : found->second;
        } else if (selector == "doubleForKey:" || selector == "floatForKey:") {
            double value = 0.0;
            if (const auto found = state().defaultDoubles.find(key);
                found != state().defaultDoubles.end()) {
                value = found->second;
            } else if (const auto scalar = state().defaultScalars.find(key);
                       scalar != state().defaultScalars.end()) {
                value = static_cast<double>(scalar->second);
            } else if (const auto object = state().defaultObjects.find(key);
                       object != state().defaultObjects.end()) {
                if (const auto payload = state().objects.find(object->second);
                    payload != state().objects.end()) {
                    if (payload->second.kind == ObjectKind::Number) {
                        value = std::strtod(payload->second.text.c_str(), nullptr);
                    } else if (payload->second.kind == ObjectKind::String) {
                        value = std::strtod(payload->second.text.c_str(), nullptr);
                    }
                }
            }
            std::memcpy(&frame.vectors[0][0], &value, sizeof(value));
            frame.vectors[0][1] = 0;
        } else {
            if (const auto found = state().defaultScalars.find(key);
                found != state().defaultScalars.end()) {
                frame.generalPurpose[0] = found->second;
            } else if (const auto found = state().defaultDoubles.find(key);
                       found != state().defaultDoubles.end()) {
                frame.generalPurpose[0] = static_cast<uint64_t>(
                    static_cast<int64_t>(found->second));
            } else {
                uint64_t result = 0;
                if (const auto object = state().defaultObjects.find(key);
                    object != state().defaultObjects.end()) {
                    if (const auto payload = state().objects.find(object->second);
                        payload != state().objects.end()) {
                        if (payload->second.kind == ObjectKind::Number) {
                            if (selector == "boolForKey:") {
                                result = (payload->second.text == "1" ||
                                          payload->second.text == "true" ||
                                          payload->second.text == "YES" ||
                                          std::strtod(payload->second.text.c_str(),
                                                      nullptr) != 0.0) ? 1U : 0U;
                            } else {
                                result = static_cast<uint64_t>(
                                    std::strtoll(payload->second.text.c_str(),
                                                 nullptr, 10));
                            }
                        } else if (payload->second.kind == ObjectKind::String) {
                            if (selector == "boolForKey:") {
                                result = (payload->second.text == "YES" ||
                                          payload->second.text == "true" ||
                                          payload->second.text == "1") ? 1U : 0U;
                            } else {
                                result = static_cast<uint64_t>(std::strtoll(
                                    payload->second.text.c_str(), nullptr, 10));
                            }
                        }
                    }
                }
                frame.generalPurpose[0] = result;
            }
        }
        return core::Status::ok();
    }

    if (selector == "setObject:forKey:" || selector == "setBool:forKey:" ||
        selector == "setInteger:forKey:" || selector == "setDouble:forKey:" ||
        selector == "setFloat:forKey:") {
        auto keyToken = frame.generalPurpose[3];
        if (selector == "setDouble:forKey:" || selector == "setFloat:forKey:") {
            // ObjC arm64 passes the scalar in v0 and the key in x2.
            keyToken = frame.generalPurpose[2];
        }
        if (!defaultsKey(frame, keyToken, key))
            return core::Status::ok();
        std::lock_guard lock(state().mutex);
        if (selector == "setObject:forKey:") {
            if (frame.generalPurpose[2] == 0) state().defaultObjects.erase(key);
            else state().defaultObjects.insert_or_assign(key, frame.generalPurpose[2]);
            state().defaultScalars.erase(key);
            state().defaultDoubles.erase(key);
        } else if (selector == "setDouble:forKey:" || selector == "setFloat:forKey:") {
            double value = 0.0;
            std::memcpy(&value, &frame.vectors[0][0], sizeof(value));
            state().defaultDoubles.insert_or_assign(key, value);
            state().defaultScalars.erase(key);
            state().defaultObjects.erase(key);
        } else {
            state().defaultScalars.insert_or_assign(key, frame.generalPurpose[2]);
            state().defaultObjects.erase(key);
            state().defaultDoubles.erase(key);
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

uint64_t win32FoundationCreateNumberObject(std::string_view text) {
    return createNumberObject(std::string(text));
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

Win32FoundationObjectCategory win32FoundationObjectCategory(
    uint64_t objectToken) noexcept {
    std::lock_guard lock(state().mutex);
    const auto found = state().objects.find(objectToken);
    if (found == state().objects.end()) {
        return Win32FoundationObjectCategory::None;
    }
    switch (found->second.kind) {
        case ObjectKind::String: return Win32FoundationObjectCategory::String;
        case ObjectKind::Array: return Win32FoundationObjectCategory::Array;
        case ObjectKind::Dictionary:
            return Win32FoundationObjectCategory::Dictionary;
        default: return Win32FoundationObjectCategory::Other;
    }
}

size_t win32FoundationArrayCount(uint64_t objectToken) noexcept {
    std::lock_guard lock(state().mutex);
    const auto found = state().objects.find(objectToken);
    if (found == state().objects.end() ||
        found->second.kind != ObjectKind::Array) {
        return 0;
    }
    return found->second.values.size();
}

bool win32FoundationArrayValue(uint64_t objectToken, size_t index,
                               uint64_t& out) noexcept {
    std::lock_guard lock(state().mutex);
    const auto found = state().objects.find(objectToken);
    if (found == state().objects.end() ||
        found->second.kind != ObjectKind::Array ||
        index >= found->second.values.size()) {
        return false;
    }
    out = found->second.values[index];
    return true;
}

bool win32FoundationDictionaryTextValue(uint64_t objectToken,
                                        std::string_view key,
                                        uint64_t& out) noexcept {
    std::lock_guard lock(state().mutex);
    const auto found = state().objects.find(objectToken);
    if (found == state().objects.end() ||
        found->second.kind != ObjectKind::Dictionary) {
        return false;
    }
    const auto value = found->second.keyedValues.find(std::string(key));
    if (value == found->second.keyedValues.end()) return false;
    out = value->second;
    return true;
}

namespace {

// Swift's String._bridgeToObjectiveCImpl returns either __SharedStringStorage
// or __StringStorage, which are Objective-C-visible Swift classes (not
// Foundation host objects). Their first word is the Swift class metadata;
// ASCII/immortal storage carries the code-unit count in the low 48 bits of
// countAndFlags with bit 63 set, and exposes contiguous UTF-8 bytes directly.
bool readSwiftNativeStringView(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t objectToken,
    std::string& out, uint64_t& utf8Address) {
    if (objectToken == 0) return false;
    uint64_t isa = 0;
    if (!readGuestScalar(frame, objectToken, isa) || isa == 0) return false;
    std::string className;
    if (!objc::windowsRuntimeClassName(isa, className)) return false;
    const bool shared =
        className.find("__SharedStringStorage") != std::string::npos;
    const bool storage =
        className.find("__StringStorage") != std::string::npos;
    if (!shared && !storage) return false;

    uint64_t countAndFlags = 0;
    if (!readGuestScalar(frame, objectToken + (shared ? 0x20U : 0x18U),
                         countAndFlags)) {
        return false;
    }
    if ((countAndFlags & (uint64_t{1} << 63)) == 0) return false;
    const uint64_t length = countAndFlags & 0x0000ffffffffffffULL;
    if (length > (1U << 24)) return false;

    uint64_t bytesAddress = objectToken + 0x20U;
    if (shared) {
        if (!readGuestScalar(frame, objectToken + 0x18U, bytesAddress) ||
            bytesAddress == 0) {
            return false;
        }
    }
    if (length != 0) {
        const auto* bytes = readableGuestBytes(
            frame, bytesAddress, static_cast<size_t>(length));
        if (bytes == nullptr) return false;
        out.assign(reinterpret_cast<const char*>(bytes),
                   static_cast<size_t>(length));
    } else {
        out.clear();
    }
    utf8Address = bytesAddress;
    return true;
}

}  // namespace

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
    uint64_t swiftUtf8Address = 0;
    if (readSwiftNativeStringView(frame, objectToken, out, swiftUtf8Address)) {
        return true;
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

void win32FoundationSetApplicationContext(std::string_view bundlePath,
                                          std::string_view executablePath,
                                          std::string_view bundleIdentifier) {
    std::lock_guard lock(state().mutex);
    state().bundlePath = normalizeFoundationPath(std::string(bundlePath));
    state().executablePath = normalizeFoundationPath(std::string(executablePath));
    state().bundleIdentifier = std::string(bundleIdentifier);
    state().mainBundle = 0;
    state().bundlesByPath.clear();
}

void win32FoundationSetGuestFunctionCallback(
    Win32FoundationGuestCallback callback) {
    std::lock_guard lock(gFoundationGuestCallbackMutex);
    gFoundationGuestCallback = std::move(callback);
}

core::Status win32FoundationPrepareHostClass(std::string_view className,
                                             void* hostClass) {
    if (hostClass == nullptr) return core::Status::ok();
    const auto addStub = [&](bool classMethod, std::string_view selector,
                             std::string_view types, bool returnSelf) {
        return objc::addWindowsHostMethodStub(
            hostClass, classMethod, objc::internSelector(selector), types,
            returnSelf);
    };
    if (className == "NSAppleEventManager") {
        auto status = addStub(false,
            "dispatchRawAppleEvent:withRawReply:handlerRefCon:",
            "v@:@@^v", false);
        if (!status) return status;
    } else if (className == "NSBundle") {
        auto status = addStub(true, "bundleForClass:", "@@:", true);
        if (!status) return status;
    } else if (className == "NSView") {
        auto status = addStub(true, "clipsToBounds", "c@:", false);
        if (!status) return status;
    } else if (className == "NSNotificationCenter") {
        for (const auto& [selector, types] : {
                 std::pair<std::string_view, std::string_view>{
                     "addObserver:selector:name:object:", "v@:@@@@"},
                 {"addObserverForName:object:queue:usingBlock:", "@@:@@@"},
                 {"removeObserver:", "v@:@"},
                 {"removeObserver:name:object:", "v@:@@@"},
                 {"postNotificationName:object:", "v@:@@"},
                 {"postNotificationName:object:userInfo:", "v@:@@@"}}) {
            auto status = addStub(false, selector, types, false);
            if (!status) return status;
        }
    }
    return core::Status::ok();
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
    else if (*kind == ObjectKind::Set) {
        objectToken = createSet({},
            classToken == reinterpret_cast<uint64_t>(state().nsMutableSetClass));
    }
    else if (*kind == ObjectKind::Dictionary) objectToken = createDictionary({});
    else if (*kind == ObjectKind::MapTable) objectToken = createMapTable();
    else if (*kind == ObjectKind::Bundle) objectToken = createBundleObject({});
    else if (*kind == ObjectKind::URL) objectToken = createURLObject({});
    else if (*kind == ObjectKind::Number) objectToken = createNumberObject("0");
    else if (*kind == ObjectKind::Date) objectToken = createDateObject(currentUnixTimeSeconds());
    else if (*kind == ObjectKind::FileManager) {
        void* object = objc::createWindowsHostObject(
            state().nsFileManagerClass);
        objectToken = reinterpret_cast<uint64_t>(object);
        if (objectToken != 0) {
            std::lock_guard lock(state().mutex);
            state().objects.emplace(objectToken,
                                    ObjectPayload{ObjectKind::FileManager});
        }
    }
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
core::Status dispatchWin32FoundationSuperMessage(
    exec::AArch64GuestServiceCallFrame& frame,
    uint64_t superClassToken, bool& handled) {
    handled = false;
    const auto kind = classKind(superClassToken);
    if (!kind.has_value()) return core::Status::ok();
    const uint64_t receiver = frame.generalPurpose[0];
    const std::string_view selector = objc::selectorName(frame.generalPurpose[1]);
    if (*kind == ObjectKind::Generic) {
        if (selector == "init") {
            frame.generalPurpose[0] = receiver;
            handled = true;
            return core::Status::ok();
        }
        if (selector == "dealloc" || selector == "release" ||
            selector == "autorelease" || selector == "retain") {
            frame.generalPurpose[0] = receiver;
            handled = true;
            return core::Status::ok();
        }
    }
    return core::Status::ok();
}

core::Status dispatchWin32FoundationMessage(
    exec::AArch64GuestServiceCallFrame& frame,
    bool& handled) {
    handled = false;
    const uint64_t receiver = frame.generalPurpose[0];
    const std::string_view selector = objc::selectorName(frame.generalPurpose[1]);
    if (std::getenv("MOSAIC_TRACE_FOUNDATION") != nullptr) {
        std::fprintf(stderr, "[MosaicFM] recv=0x%llx sel=%.*s\n",
                     static_cast<unsigned long long>(receiver),
                     static_cast<int>(selector.size()), selector.data());
        std::fflush(stderr);
    }

    if ((selector == "willChangeValueForKey:" ||
         selector == "didChangeValueForKey:") &&
        !objc::resolveMethod(receiver, frame.generalPurpose[1], true)
             .has_value()) {
        std::string receiverClassName;
        if (objc::isWindowsHostClass(reinterpret_cast<void*>(receiver)) ||
            objc::windowsRuntimeClassName(receiver, receiverClassName)) {
            frame.generalPurpose[0] = receiver;
            handled = true;
            return core::Status::ok();
        }
    }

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
        uint64_t hostClass = 0;
        std::string receiverClassName;
        if (objc::windowsHostObjectClass(receiver, hostClass) &&
            objc::isWindowsHostClass(reinterpret_cast<void*>(hostClass)) &&
            objc::windowsRuntimeClassName(hostClass, receiverClassName) &&
            (receiverClassName == "NSRecursiveLock" ||
             receiverClassName == "NSLock")) {
            if (selector == "init" || selector == "lock" ||
                selector == "unlock" || selector == "setName:") {
                frame.generalPurpose[0] = receiver;
                handled = true;
                return core::Status::ok();
            }
            if (selector == "tryLock" || selector == "lockBeforeDate:") {
                frame.generalPurpose[0] = 1;
                handled = true;
                return core::Status::ok();
            }
        }
        std::string swiftText;
        uint64_t swiftUtf8Address = 0;
        if (readSwiftNativeStringView(frame, receiver, swiftText,
                                      swiftUtf8Address)) {
            payload.kind = ObjectKind::String;
            payload.text = std::move(swiftText);
            payload.utf8Address = swiftUtf8Address;
        } else {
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
    }

    if (payload.kind == ObjectKind::String)
        return dispatchStringMessage(frame, payload, selector, handled);
    if (payload.kind == ObjectKind::Array)
        return dispatchArrayMessage(frame, receiver, payload, selector, handled);
    if (payload.kind == ObjectKind::Set)
        return dispatchSetMessage(frame, receiver, payload, selector, handled);
    if (payload.kind == ObjectKind::Dictionary)
        return dispatchDictionaryMessage(frame, receiver, payload, selector, handled);
    if (payload.kind == ObjectKind::MapTable)
        return dispatchMapTableMessage(frame, receiver, selector, handled);
    if (payload.kind == ObjectKind::Bundle)
        return dispatchBundleMessage(frame, receiver, payload, selector, handled);
    if (payload.kind == ObjectKind::URL)
        return dispatchURLMessage(frame, receiver, payload, selector, handled);
    if (payload.kind == ObjectKind::Number)
        return dispatchNumberMessage(frame, receiver, payload, selector, handled);
    if (payload.kind == ObjectKind::Date)
        return dispatchDateMessage(frame, receiver, payload, selector, handled);
    if (payload.kind == ObjectKind::UserDefaults)
        return dispatchUserDefaultsMessage(frame, selector, handled);
    if (payload.kind == ObjectKind::ProcessInfo)
        return dispatchProcessInfoMessage(frame, selector, handled);
    if (payload.kind == ObjectKind::Thread)
        return dispatchThreadMessage(frame, selector, handled);
    if (payload.kind == ObjectKind::FileManager)
        return dispatchFileManagerMessage(frame, receiver, selector, handled);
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
    if (symbol == "_NSDictionaryOfVariableBindings") {
        return geometryResult([](auto& frame) {
            frame.generalPurpose[0] = createDictionary({});
            return core::Status::ok();
        });
    }
    if (symbol == "_NSErrorWithFilePathErrnoAndVariant" ||
        symbol == "_NSMethodExceptionProem") {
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
                const uint64_t clsToken = frame.generalPurpose[0];
                {
                    std::lock_guard lock(state().mutex);
                    if (const auto cached = state().classNameStrings.find(clsToken);
                        cached != state().classNameStrings.end()) {
                        frame.generalPurpose[0] = cached->second;
                        return core::Status::ok();
                    }
                }
                std::string className;
                if (!objc::windowsRuntimeClassName(clsToken, className) ||
                    className.empty()) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const uint64_t string = createString(std::move(className));
                if (string == 0) {
                    return core::Status::error(core::StatusCode::InternalError,
                                               "Foundation class-name allocation failed");
                }
                {
                    std::lock_guard lock(state().mutex);
                    state().classNameStrings.emplace(clsToken, string);
                }
                frame.generalPurpose[0] = string;
                return core::Status::ok();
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
