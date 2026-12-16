// Mosaic — CoreFoundation C runtime for translated Darwin guests on Win32.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32CoreFoundationRuntime.h"

#if defined(_WIN32)

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <mosaic/exec/AArch64HostCallBridge.h>

#include "Win32FoundationRuntime.h"
#include "Win32ProviderBridge.h"
#include "Win32ProviderMemory.h"

namespace mosaic::runtime::detail {
namespace {

constexpr size_t kArenaSize = 64U * 1024U;
constexpr uint64_t kStringTypeId = 0x4d5343460001ULL;
constexpr uint64_t kArrayTypeId = 0x4d5343460002ULL;
constexpr uint64_t kBooleanTypeId = 0x4d5343460003ULL;
constexpr uint64_t kDictionaryTypeId = 0x4d5343460004ULL;
constexpr uint64_t kNumberTypeId = 0x4d5343460005ULL;
enum class ObjectKind { String, Array, Boolean, Dictionary, Number, URL, Bundle, Opaque };

struct Object {
    ObjectKind kind = ObjectKind::String;
    size_t retainCount = 1;
    bool immortal = false;
    std::string text;
    std::vector<uint64_t> values;
    std::vector<std::pair<uint64_t, uint64_t>> entries;
    bool booleanValue = false;
    int64_t numberValue = 0;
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
        object.text = std::move(path);
        objects.emplace(address, std::move(object));
        return address;
    }

    uint64_t createBundle(std::string path, bool immortal = false) {
        const uint64_t address = allocate(16, 8);
        if (address == 0) return 0;
        Object object;
        object.kind = ObjectKind::Bundle;
        object.immortal = immortal;
        object.text = std::move(path);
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
        const uint64_t object = value.createOpaque();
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
            if (found->second.kind == ObjectKind::String) return kStringTypeId;
            if (found->second.kind == ObjectKind::Array) return kArrayTypeId;
            if (found->second.kind == ObjectKind::Boolean) return kBooleanTypeId;
            if (found->second.kind == ObjectKind::Dictionary) return kDictionaryTypeId;
            if (found->second.kind == ObjectKind::Number) return kNumberTypeId;
            return 0;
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

bool dictionaryKeysEqualLocked(const State& value, uint64_t lhs, uint64_t rhs) {
    if (lhs == rhs) return true;
    const auto left = value.objects.find(lhs);
    const auto right = value.objects.find(rhs);
    return left != value.objects.end() && right != value.objects.end() &&
           left->second.kind == ObjectKind::String &&
           right->second.kind == ObjectKind::String &&
           left->second.text == right->second.text;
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
            if (symbol == "CFPreferencesCopyAppValue") {
                frame.generalPurpose[0] = 0;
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
            if (symbol == "_CFStringGetLength2") {
                std::string text;
                if (!stringValue(frame, frame.generalPurpose[0], text)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                // CFStringGetLength counts UTF-16 code units. ASCII is the
                // common case; count non-ASCII bytes as one UTF-16 unit each
                // (the approximation is sufficient for length queries).
                uint64_t units = 0;
                for (const unsigned char ch : text) {
                    units += (ch & 0xC0) == 0x80 ? 0 : 1;
                }
                frame.generalPurpose[0] = units;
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
            if (symbol == "CFDictionaryAddValue") {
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
                {
                    std::lock_guard lock(state().mutex);
                    const auto found = state().objects.find(frame.generalPurpose[0]);
                    if (found == state().objects.end() ||
                        found->second.kind != ObjectKind::Number) {
                        frame.generalPurpose[0] = 0;
                        return core::Status::ok();
                    }
                    value = found->second.numberValue;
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
                    const float converted = static_cast<float>(value);
                    std::memcpy(destination, &converted, sizeof(converted));
                } else if (type == 6 || type == 13 || type == 16) {
                    const double converted = static_cast<double>(value);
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
core::Status win32CoreFoundationSetApplicationContext(
    std::string_view bundlePath, std::string_view executablePath,
    std::string_view bundleIdentifier) {
    if (bundlePath.empty() || executablePath.empty()) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "CoreFoundation application context requires bundle and executable paths");
    }
    std::lock_guard lock(state().mutex);
    state().bundlePath = std::filesystem::path(bundlePath).generic_string();
    state().executablePath = std::filesystem::path(executablePath).generic_string();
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
        symbol == "__CFRecordAllocationEvent";
    const bool supportedTail = symbol == "CFPreferencesCopyAppValue" ||
        symbol == "CFRelease" || symbol == "CFRetain" ||
        symbol == "CFStringGetCString" || symbol == "CFStringGetTypeID" ||
        symbol == "CFStringGetMaximumSizeOfFileSystemRepresentation" ||
        symbol == "CFStringGetFileSystemRepresentation";
    if (!supported && !supportedTail) {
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
