// Mosaic — CoreServices Unicode collation for translated Darwin guests on Win32.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32CoreServicesProvider.h"

#if defined(_WIN32)

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm>
#include <array>
#include <climits>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <unordered_map>
#include <vector>

#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/objc/RuntimeBridge.h>
#include <mosaic/objc/WindowsHostRuntime.h>

#include "Win32DarwinMath.h"
#include "Win32CoreFoundationRuntime.h"
#include "Win32ProviderBridge.h"
#include "Win32ProviderMemory.h"

namespace mosaic::runtime::detail {
namespace {
constexpr int32_t kNoErr = 0;
constexpr int32_t kParamErr = -50;
constexpr int32_t kCollateBufferTooSmall = -29506;

constexpr uint32_t kComposeInsensitive = 1U << 1;
constexpr uint32_t kWidthInsensitive = 1U << 2;
constexpr uint32_t kCaseInsensitive = 1U << 3;
constexpr uint32_t kDiacriticInsensitive = 1U << 4;
constexpr uint32_t kPunctuationSignificant = 1U << 15;
constexpr uint32_t kDigitsAsNumber = 1U << 17;

struct Collator {
    uint32_t options = 0;
};

struct FSEventStream {
    uint64_t callback = 0;
    uint64_t context = 0;
    uint64_t paths = 0;
    uint64_t sinceWhen = 0;
    uint64_t dispatchQueue = 0;
    uint64_t latestEventId = 0;
    uint32_t flags = 0;
    bool started = false;
    bool valid = true;
};

struct State {
    std::mutex mutex;
    std::unordered_map<uint64_t, std::unique_ptr<Collator>> collators;
    std::unordered_map<uint64_t, std::unique_ptr<FSEventStream>> eventStreams;
    uint64_t currentEventId = 1;
};

State& state() {
    static State value;
    return value;
}

constexpr std::array<std::string_view, 7> kLaunchServicesClasses{{
    "LSApplicationRecord", "LSApplicationWorkspace",
    "LSApplicationExtensionRecord", "LSBundleProxy", "LSBundleRecord",
    "LSApplicationProxy", "LSDatabaseContext"}};

struct LaunchServicesState {
    std::mutex mutex;
    bool classesReady = false;
    std::array<void*, kLaunchServicesClasses.size()> classes{};
};

LaunchServicesState& launchServicesState() {
    static LaunchServicesState value;
    return value;
}

core::Status ensureLaunchServicesClasses() {
    auto& value = launchServicesState();
    std::lock_guard lock(value.mutex);
    if (value.classesReady) return core::Status::ok();
    void* objectClass = nullptr;
    auto status = objc::ensureWindowsHostClass("NSObject", {}, objectClass);
    if (!status) return status;
    for (size_t index = 0; index < kLaunchServicesClasses.size(); ++index) {
        void* cls = nullptr;
        status = objc::ensureWindowsHostClass(
            std::string(kLaunchServicesClasses[index]), "NSObject", cls);
        if (!status) return status;
        if (cls == nullptr) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "libobjc2 did not create LaunchServices class");
        }
        value.classes[index] = cls;
    }
    value.classesReady = true;
    return core::Status::ok();
}
std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}

DWORD windowsCollationFlags(uint32_t options) noexcept {
    DWORD flags = 0;
    if ((options & kWidthInsensitive) != 0U) flags |= NORM_IGNOREWIDTH;
    if ((options & kCaseInsensitive) != 0U) flags |= NORM_IGNORECASE;
    if ((options & kDiacriticInsensitive) != 0U) flags |= NORM_IGNORENONSPACE;
    if ((options & kPunctuationSignificant) == 0U) flags |= NORM_IGNORESYMBOLS;
#ifdef SORT_DIGITSASNUMBERS
    if ((options & kDigitsAsNumber) != 0U) flags |= SORT_DIGITSASNUMBERS;
#endif
    (void)kComposeInsensitive;
    return flags;
}

void setOSStatus(exec::AArch64GuestServiceCallFrame& frame, int32_t status) {
    frame.generalPurpose[0] = static_cast<uint64_t>(static_cast<int64_t>(status));
}
core::Status readUtf16(
    const exec::AArch64GuestServiceCallFrame& frame,
    uint64_t address, uint64_t length, std::wstring& out,
    std::string_view label) {
    if (length > static_cast<uint64_t>(INT_MAX)) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   std::string(label) + " is too long");
    }
    if (length == 0) {
        out.clear();
        return core::Status::ok();
    }
    std::vector<uint8_t> bytes;
    auto status = copyGuestBytes(frame, address,
                                 static_cast<size_t>(length) * sizeof(uint16_t),
                                 bytes, label);
    if (!status) return status;
    out.resize(static_cast<size_t>(length));
    std::memcpy(out.data(), bytes.data(), bytes.size());
    return core::Status::ok();
}
int compareUtf16(std::wstring_view left, std::wstring_view right,
                 uint32_t options, bool& equivalent) {
    const int result = CompareStringEx(
        LOCALE_NAME_USER_DEFAULT, windowsCollationFlags(options),
        left.data(), static_cast<int>(left.size()),
        right.data(), static_cast<int>(right.size()),
        nullptr, nullptr, 0);
    if (result == 0) return INT_MIN;
    equivalent = result == CSTR_EQUAL;
    if (result == CSTR_LESS_THAN) return -1;
    if (result == CSTR_GREATER_THAN) return 1;
    return 0;
}

core::Status writeComparisonOutputs(
    exec::AArch64GuestServiceCallFrame& frame,
    uint64_t equivalentAddress, uint64_t orderAddress,
    bool equivalent, int32_t order) {
    auto* equivalentOut = writableGuestBytes(frame, equivalentAddress, 1);
    auto* orderOut = writableGuestBytes(frame, orderAddress, sizeof(order));
    if (equivalentOut == nullptr || orderOut == nullptr) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Carbon collation outputs are not writable");
    }
    *equivalentOut = equivalent ? 1U : 0U;
    std::memcpy(orderOut, &order, sizeof(order));
    return core::Status::ok();
}
bool makeSortKey(std::wstring_view text, uint32_t options,
                 std::vector<uint8_t>& out) {
    const DWORD flags = LCMAP_SORTKEY | windowsCollationFlags(options);
    const int required = LCMapStringEx(
        LOCALE_NAME_USER_DEFAULT, flags,
        text.data(), static_cast<int>(text.size()),
        nullptr, 0, nullptr, nullptr, 0);
    if (required <= 0) return false;

    out.resize(static_cast<size_t>(required));
    const int written = LCMapStringEx(
        LOCALE_NAME_USER_DEFAULT, flags,
        text.data(), static_cast<int>(text.size()),
        reinterpret_cast<wchar_t*>(out.data()), required,
        nullptr, nullptr, 0);
    if (written <= 0) return false;
    out.resize(static_cast<size_t>(written));
    if (!out.empty() && out.back() == 0) out.pop_back();
    return true;
}

bool collatorOptions(uint64_t token, uint32_t& options) {
    std::lock_guard lock(state().mutex);
    const auto found = state().collators.find(token);
    if (found == state().collators.end()) return false;
    options = found->second->options;
    return true;
}
core::Status bindCompareTextDefault(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress) {
    return bindWin32ProviderCall("CoreServices", identity, bridge,
        [](auto& frame) {
            const uint32_t options = static_cast<uint32_t>(frame.generalPurpose[0]);
            std::wstring left;
            std::wstring right;
            auto status = readUtf16(frame, frame.generalPurpose[1],
                                    frame.generalPurpose[2], left, "left collation text");
            if (!status) return status;
            status = readUtf16(frame, frame.generalPurpose[3],
                               frame.generalPurpose[4], right, "right collation text");
            if (!status) return status;
            bool equivalent = false;
            const int order = compareUtf16(left, right, options, equivalent);
            if (order == INT_MIN) {
                setOSStatus(frame, kParamErr);
                return core::Status::ok();
            }
            status = writeComparisonOutputs(frame, frame.generalPurpose[5],
                                            frame.generalPurpose[6], equivalent, order);
            if (!status) return status;
            setOSStatus(frame, kNoErr);
            return core::Status::ok();
        }, guestAddress);
}
core::Status bindCreateCollator(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress) {
    return bindWin32ProviderCall("CoreServices", identity, bridge,
        [](auto& frame) {
            auto* output = writableGuestBytes(frame, frame.generalPurpose[3], sizeof(uint64_t));
            if (output == nullptr) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "CollatorRef output is not writable");
            }
            auto collator = std::make_unique<Collator>();
            collator->options = static_cast<uint32_t>(frame.generalPurpose[2]);
            const uint64_t token = reinterpret_cast<uint64_t>(collator.get());
            {
                std::lock_guard lock(state().mutex);
                state().collators.emplace(token, std::move(collator));
            }
            std::memcpy(output, &token, sizeof(token));
            setOSStatus(frame, kNoErr);
            return core::Status::ok();
        }, guestAddress);
}
core::Status bindGetCollationKey(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress) {
    return bindWin32ProviderCall("CoreServices", identity, bridge,
        [](auto& frame) {
            uint32_t options = 0;
            if (!collatorOptions(frame.generalPurpose[0], options)) {
                setOSStatus(frame, kParamErr);
                return core::Status::ok();
            }
            std::wstring text;
            auto status = readUtf16(frame, frame.generalPurpose[1],
                                    frame.generalPurpose[2], text, "collation-key text");
            if (!status) return status;
            std::vector<uint8_t> payload;
            if (!makeSortKey(text, options, payload)) {
                setOSStatus(frame, kParamErr);
                return core::Status::ok();
            }

            const size_t requiredBytes = 16U + payload.size();
            const uint64_t requiredValues = (requiredBytes + 3U) / 4U;
            auto* actual = writableGuestBytes(frame, frame.generalPurpose[4], sizeof(uint64_t));
            if (actual == nullptr)
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "collation-key size output is not writable");
            std::memcpy(actual, &requiredValues, sizeof(requiredValues));
            if (frame.generalPurpose[3] < requiredValues) {
                setOSStatus(frame, kCollateBufferTooSmall);
                return core::Status::ok();
            }
            const size_t alignedBytes = static_cast<size_t>(requiredValues) * 4U;
            auto* output = writableGuestBytes(frame, frame.generalPurpose[5], alignedBytes);
            if (output == nullptr)
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "collation-key output is not writable");

            std::memset(output, 0, alignedBytes);
            const uint64_t header[2]{options, static_cast<uint64_t>(payload.size())};
            std::memcpy(output, header, sizeof(header));
            if (!payload.empty())
                std::memcpy(output + sizeof(header), payload.data(), payload.size());
            setOSStatus(frame, kNoErr);
            return core::Status::ok();
        }, guestAddress);
}

core::Status bindDisposeCollator(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress) {
    return bindWin32ProviderCall("CoreServices", identity, bridge,
        [](auto& frame) {
            auto* tokenBytes = writableGuestBytes(frame, frame.generalPurpose[0], sizeof(uint64_t));
            if (tokenBytes == nullptr) {
                setOSStatus(frame, kParamErr);
                return core::Status::ok();
            }
            uint64_t token = 0;
            std::memcpy(&token, tokenBytes, sizeof(token));
            bool removed = false;
            {
                std::lock_guard lock(state().mutex);
                removed = state().collators.erase(token) != 0;
            }
            if (removed) {
                const uint64_t zero = 0;
                std::memcpy(tokenBytes, &zero, sizeof(zero));
            }
            setOSStatus(frame, removed ? kNoErr : kParamErr);
            return core::Status::ok();
        }, guestAddress);
}


core::Status bindUCKeyTranslate(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress) {
    return bindWin32ProviderCall("CoreServices", identity, bridge,
        [](auto& frame) {
            // Mosaic exposes no fabricated UCKeyboardLayout blob on Win32.
            // Darwin specifies paramErr for a null/invalid layout pointer; Qt
            // falls back before calling this when the TIS layout property is null.
            setOSStatus(frame, kParamErr);
            return core::Status::ok();
        }, guestAddress);
}

core::Status bindCopyDefaultApplicationURL(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress) {
    return bindWin32ProviderCall("CoreServices", identity, bridge,
        [](auto& frame) {
            const uint64_t errorAddress = frame.generalPurpose[2];
            if (errorAddress != 0) {
                auto* errorOut = writableGuestBytes(frame, errorAddress, sizeof(uint64_t));
                if (errorOut == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "LaunchServices error output is not writable");
                }
                const uint64_t noError = 0;
                std::memcpy(errorOut, &noError, sizeof(noError));
            }
            // Windows associations do not identify a Darwin application bundle.
            // A null result is the native LaunchServices failure contract and lets
            // callers use their platform-independent fallback without fabricated data.
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }, guestAddress);
}

core::Status resolveLaunchServicesClassSymbol(
    std::string_view symbol, uint64_t& guestAddress, bool& handled) {
    handled = false;
    constexpr std::string_view kClassPrefix = "OBJC_CLASS_$_";
    constexpr std::string_view kMetaClassPrefix = "OBJC_METACLASS_$_";
    bool metaclass = false;
    std::string_view className;
    if (symbol.starts_with(kClassPrefix)) {
        className = symbol.substr(kClassPrefix.size());
    } else if (symbol.starts_with(kMetaClassPrefix)) {
        className = symbol.substr(kMetaClassPrefix.size());
        metaclass = true;
    } else {
        return core::Status::ok();
    }
    for (size_t index = 0; index < kLaunchServicesClasses.size(); ++index) {
        if (className != kLaunchServicesClasses[index]) continue;
        auto status = ensureLaunchServicesClasses();
        if (!status) return status;
        guestAddress = metaclass
            ? reinterpret_cast<uint64_t>(objc::nativeMetaClass(className))
            : reinterpret_cast<uint64_t>(launchServicesState().classes[index]);
        if (guestAddress == 0) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "libobjc2 did not expose LaunchServices class");
        }
        handled = true;
        return core::Status::ok();
    }
    return core::Status::ok();
}

core::Status bindLaunchServicesCalls(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(identity));
    return bindWin32ProviderCall("CoreServices", identity, bridge,
        [symbol](auto& frame) {
            const auto nullResult = [&]() {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            };
            const auto statusResult = [&](int32_t value) {
                frame.generalPurpose[0] = static_cast<uint64_t>(
                    static_cast<int64_t>(value));
                return core::Status::ok();
            };
            if (symbol == "_LSCopyApplicationInformation" ||
                symbol == "_LSCopyMatchingApplicationsWithItems" ||
                symbol == "_LSCopyApplicationInformationItem" ||
                symbol == "_LSCopyMetaApplicationInformationItem" ||
                symbol == "_LSCopyFrontApplication" ||
                symbol == "_LSGetCurrentApplicationASN") {
                // Windows has no LaunchServices application database. The
                // private SPI returns NULL, which callers already handle by
                // falling back to their platform-independent path.
                return nullResult();
            }
            if (symbol == "LSFindApplicationForInfo") {
                // Deprecated LaunchServices lookup: kLSApplicationNotFoundErr.
                // LSInfoDeprecated.h leaves outAppRef/outAppURL optional and
                // only fills them on success.
                return statusResult(-10814);
            }
            if (symbol == "_LSCopyRunningApplicationArray") {
                const std::array<uint64_t, 0> none{};
                frame.generalPurpose[0] = win32CoreFoundationCreateArray(none);
                return core::Status::ok();
            }
            if (symbol == "AESendMessage") {
                return statusResult(-1743);  // errAEEventNotPermitted
            }
            if (symbol == "AECreateDesc" || symbol == "AEGetDescData" ||
                symbol == "CreateObjSpecifier") {
                return statusResult(-50);  // paramErr
            }
            if (symbol == "AEDisposeDesc") {
                return statusResult(0);
            }
            if (symbol == "LSSetDefaultHandlerForURLScheme") {
                return statusResult(-10810);  // kLSUnknownErr
            }
            if (symbol == "_UTTypeGetStatus") {
                return nullResult();
            }
            if (symbol == "LSCopyApplicationURLsForBundleIdentifier" ||
                symbol == "LSCopyApplicationURLsForURL") {
                const std::array<uint64_t, 0> none{};
                frame.generalPurpose[0] = win32CoreFoundationCreateArray(none);
                return core::Status::ok();
            }
            if (symbol == "LSCopyDefaultApplicationURLForContentType" ||
                symbol == "UTTypeCreatePreferredIdentifierForTag" ||
                symbol == "UTTypeCopyPreferredTagWithClass" ||
                symbol == "UTTypeCopyDescription" ||
                symbol == "UTCreateStringForOSType") {
                // No registered application or preferred tag database exists
                // on Win32; NULL is the documented failure result.
                if (symbol == "UTTypeCopyDescription" &&
                    frame.generalPurpose[0] != 0) {
                    std::string identifier;
                    if (win32CoreFoundationStringValue(
                            frame, frame.generalPurpose[0], identifier)) {
                        frame.generalPurpose[0] =
                            win32CoreFoundationCreateString(identifier, false);
                        return core::Status::ok();
                    }
                }
                return nullResult();
            }
            if (symbol == "UTTypeConformsTo") {
                std::string uti;
                std::string conformsTo;
                const bool both = win32CoreFoundationStringValue(
                    frame, frame.generalPurpose[0], uti) &&
                    win32CoreFoundationStringValue(
                        frame, frame.generalPurpose[1], conformsTo);
                frame.generalPurpose[0] = both && uti == conformsTo ? 1U : 0U;
                return core::Status::ok();
            }
            if (symbol == "UTTypeIsDeclared" ||
                symbol == "UTTypeIsDynamic" ||
                symbol == "CSBackupIsItemExcluded") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "UTTypeCopyParentIdentifiers" ||
                symbol == "UTTypeCopyDeclaration") {
                if (symbol == "UTTypeCopyDeclaration") return nullResult();
                const std::array<uint64_t, 0> none{};
                frame.generalPurpose[0] = win32CoreFoundationCreateArray(none);
                return core::Status::ok();
            }
            if (symbol == "LSOpenCFURLRef" ||
                symbol == "LSOpenFromURLSpec" ||
                symbol == "LSOpenURLsWithRole" ||
                symbol == "_LSOpenURLsWithCompletionHandler" ||
                symbol == "_LSRegisterURLWithOptions" ||
                symbol == "LSRegisterURL") {
                // kLSApplicationNotFoundErr / kLSUnknownErr: capacity failure.
                return statusResult(symbol.starts_with("LSRegister") ||
                                            symbol.starts_with("_LSRegister")
                                        ? -10810 : -10814);
            }
            if (symbol == "CSBackupSetItemExcluded" ||
                symbol == "_LSSetApplicationInformationItem" ||
                symbol == "_LSRegisterURL") {
                return statusResult(-10810);
            }
            if (symbol == "_LSVersionNumberCompare") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            return nullResult();
        }, guestAddress);
}

core::Status bindFSEventStream(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(identity));
    return bindWin32ProviderCall("CoreServices", identity, bridge,
        [symbol](auto& frame) {
            if (symbol == "FSEventStreamCreate") {
                auto stream = std::make_unique<FSEventStream>();
                stream->callback = frame.generalPurpose[1];
                stream->context = frame.generalPurpose[2];
                stream->paths = frame.generalPurpose[3];
                stream->sinceWhen = frame.generalPurpose[4];
                stream->flags = static_cast<uint32_t>(frame.generalPurpose[5]);
                std::lock_guard lock(state().mutex);
                stream->latestEventId = state().currentEventId;
                const uint64_t token = reinterpret_cast<uint64_t>(stream.get());
                state().eventStreams.emplace(token, std::move(stream));
                frame.generalPurpose[0] = token;
                return core::Status::ok();
            }
            if (symbol == "FSEventsGetCurrentEventId") {
                std::lock_guard lock(state().mutex);
                frame.generalPurpose[0] = state().currentEventId;
                return core::Status::ok();
            }
            if (symbol == "FSEventStreamCopyPathsBeingWatched") {
                const std::array<uint64_t, 0> none{};
                frame.generalPurpose[0] = win32CoreFoundationCreateArray(none);
                return core::Status::ok();
            }
            if (symbol == "FSEventStreamScheduleWithRunLoop" ||
                symbol == "FSEventStreamUnscheduleFromRunLoop") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            const uint64_t token = frame.generalPurpose[0];
            std::lock_guard lock(state().mutex);
            const auto found = state().eventStreams.find(token);
            if (symbol == "FSEventStreamRelease") {
                if (found != state().eventStreams.end()) state().eventStreams.erase(found);
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (found == state().eventStreams.end()) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            auto& stream = *found->second;
            if (symbol == "FSEventStreamStart") {
                if (stream.valid) stream.started = true;
                frame.generalPurpose[0] = stream.valid ? 1 : 0;
                return core::Status::ok();
            }
            if (symbol == "FSEventStreamStop") {
                stream.started = false;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "FSEventStreamInvalidate") {
                stream.started = false;
                stream.valid = false;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "FSEventStreamSetDispatchQueue") {
                stream.dispatchQueue = frame.generalPurpose[1];
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "FSEventStreamFlushSync" ||
                symbol == "FSEventStreamFlushAsync") {
                if (stream.started && stream.valid) stream.latestEventId = state().currentEventId;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "FSEventStreamGetLatestEventId") {
                frame.generalPurpose[0] = stream.latestEventId;
                return core::Status::ok();
            }
            return core::Status::error(core::StatusCode::Unsupported,
                                       "unsupported translated FSEvents call: " + symbol);
        }, guestAddress);
}

// ---- Spotlight metadata ----------------------------------------------------
//
// Windows has no Spotlight index. Mosaic models an empty (indexing-disabled)
// store: queries execute successfully with zero results, and items never carry
// attributes. Every answer below is the documented "no result" value for the
// API instead of fabricated metadata.

std::mutex& spotlightSlotMutex() {
    static std::mutex value;
    return value;
}

std::unordered_map<std::string, uint64_t>& spotlightSlots() {
    static std::unordered_map<std::string, uint64_t> value;
    return value;
}

uint64_t allocateSpotlightSlot(std::string_view symbol, uint64_t value) {
    std::lock_guard lock(spotlightSlotMutex());
    auto& slots = spotlightSlots();
    if (const auto existing = slots.find(std::string(symbol));
        existing != slots.end()) {
        return existing->second;
    }
    auto* slot = new (std::nothrow) uint64_t(value);
    if (slot == nullptr) return 0;
    const auto address = reinterpret_cast<uint64_t>(slot);
    mosaic::exec::registerHostReadableRange(address, sizeof(uint64_t));
    mosaic::exec::registerHostWritableRange(address, sizeof(uint64_t));
    slots.emplace(std::string(symbol), address);
    return address;
}

constexpr std::array<
    std::pair<std::string_view, std::string_view>, 43>
    kLaunchServicesStringConstants{{
        {"_kLSPIDKey", "pid"},
        {"_kLSOriginalPIDKey", "originalPid"},
        {"_kLSDisplayNameKey", "LSDisplayName"},
        {"_kLSASNKey", "LSASN"},
        {"_kLSApplicationTypeKey", "ApplicationType"},
        {"_kLSBundleIdentifierLowerCaseKey", "BundleIdentifierLowerCase"},
        {"_kLSBundlePathKey", "LSBundlePath"},
        {"_kLSPermittedFrontASNsArrayKey", "LSPermittedFrontASNs"},
        {"_kLSSessionAttributesKey", "LSSessionAttributes"},
        {"_kLSOpenOptionArgumentsKey", "_kLSOpenOptionArgumentsKey"},
        {"_kLSOpenOptionEnvironmentVariablesKey",
         "_kLSOpenOptionEnvironmentVariablesKey"},
        {"_kLSOpenOptionLaunchStdErrPathKey",
         "_kLSOpenOptionLaunchStdErrPathKey"},
        {"_kLSOpenOptionLaunchStdOutPathKey",
         "_kLSOpenOptionLaunchStdOutPathKey"},
        {"_kLSOpenOptionLaunchStdInPathKey",
         "_kLSOpenOptionLaunchStdInPathKey"},
        {"_kLSOpenOptionPreferRunningInstanceKey",
         "_kLSOpenOptionPreferRunningInstanceKey"},
        {"_kLSOpenOptionStopProcessKey", "_kLSOpenOptionStopProcessKey"},
        {"_kLSOpenOptionWaitForApplicationToCheckInKey",
         "_kLSOpenOptionWaitForApplicationToCheckInKey"},
        {"_kLSOpenOptionActivateKey", "_kLSOpenOptionActivateKey"},
        {"_kLSOpenOptionArchitectureKey", "_kLSOpenOptionArchitectureKey"},
        {"_kLSOpenOptionArchitectureSubtypeKey",
         "_kLSOpenOptionArchitectureSubtypeKey"},
        {"_kLSOpenOptionIncludeCurrentEnvironmentValuesKey",
         "_kLSOpenOptionIncludeCurrentEnvironmentValuesKey"},
        {"kUTTagClassFilenameExtension", "public.filename-extension"},
        {"kUTTagClassMIMEType", "public.mime-type"},
        {"kUTTypeAppleICNS", "com.apple.icns"},
        {"kUTTypeAudio", "public.audio"},
        {"kUTTypeData", "public.data"},
        {"kUTTypeGIF", "com.compuserve.gif"},
        {"kUTTypeHTML", "public.html"},
        {"kUTTypeImage", "public.image"},
        {"kUTTypeJPEG", "public.jpeg"},
        {"kUTTypeMovie", "public.movie"},
        {"kUTTypePNG", "public.png"},
        {"kUTTypePlainText", "public.plain-text"},
        {"kUTTypeTIFF", "public.tiff"},
        {"kUTTypeTagSpecificationKey", "UTTypeTagSpecification"},
        {"kUTTypeXMLPropertyList", "com.apple.xml-property-list"},
        {"kUTTypeZipArchive", "public.zip-archive"},
        {"kLSQuarantineAgentNameKey", "LSQuarantineAgentName"},
        {"kLSQuarantineOriginURLKey", "LSQuarantineOriginURL"},
        {"kLSQuarantineTimeStampKey", "LSQuarantineTimeStamp"},
        {"kLSQuarantineDataURLKey", "LSQuarantineDataURL"},
        {"kLSQuarantineTypeKey", "LSQuarantineType"},
        {"kLSQuarantineTypeOtherDownload", "LSQuarantineTypeOtherDownload"},
    }};

bool spotlightDataSymbol(std::string_view symbol, uint64_t& address) {
    if (symbol == "kMDItemPath") {
        // The Spotlight query language and `mdls` print attribute names
        // verbatim ("kMDItemPath"), and Foundation documents
        // NSMetadataItemPathKey as this attribute; the exported CFString holds
        // that attribute name.
        const uint64_t string = win32CoreFoundationCreateString("kMDItemPath");
        if (string == 0) return false;
        address = allocateSpotlightSlot(symbol, string);
        return address != 0;
    }
    if (symbol == "kMDItemLastUsedDate") {
        const uint64_t string = win32CoreFoundationCreateString("kMDItemLastUsedDate");
        if (string == 0) return false;
        address = allocateSpotlightSlot(symbol, string);
        return address != 0;
    }
    static constexpr std::array<std::string_view, 10> kAdditionalMDItemAttributes{{
        "kMDItemContentCreationDate", "kMDItemContentModificationDate",
        "kMDItemContentTypeTree", "kMDItemDisplayName",
        "kMDItemFSContentChangeDate", "kMDItemFSCreationDate",
        "kMDItemFSName", "kMDItemFSOwnerGroupID", "kMDItemFSOwnerUserID",
        "kMDItemFSSize"}};
    for (const auto attribute : kAdditionalMDItemAttributes) {
        if (symbol != attribute) continue;
        // Spotlight attribute identifiers are CFString constants whose values
        // are the attribute names accepted by MDQuery (CoreServices/MDItem.h).
        const uint64_t string = win32CoreFoundationCreateString(symbol);
        if (string == 0) return false;
        address = allocateSpotlightSlot(symbol, string);
        return address != 0;
    }
    if (symbol.starts_with("NSMetadataItem") && symbol.ends_with("Key")) {
        // Foundation/NSMetadataAttributes.h documents that these constants are
        // equal to the corresponding CoreServices/MDItem.h attribute keys.
        std::string attribute("kMDItem");
        attribute.append(symbol.substr(
            std::string_view("NSMetadataItem").size(),
            symbol.size() - std::string_view("NSMetadataItem").size() - 3U));
        const uint64_t string = win32CoreFoundationCreateString(attribute);
        if (string == 0) return false;
        address = allocateSpotlightSlot(symbol, string);
        return address != 0;
    }
    // MDItem.h publishes these metadata attribute keys; Spotlight attribute
    // names (the CFString values) are the same ASCII names printed by mdls and
    // accepted in the query language.
    static constexpr std::array<std::string_view, 17> kMDItemAttributes{{
        "kMDItemAudioChannelCount", "kMDItemAuthors", "kMDItemCodecs",
        "kMDItemColorSpace", "kMDItemDescription", "kMDItemDurationSeconds",
        "kMDItemHasAlphaChannel", "kMDItemKeywords", "kMDItemNumberOfPages",
        "kMDItemPageHeight", "kMDItemPageWidth", "kMDItemPixelHeight",
        "kMDItemPixelWidth", "kMDItemResolutionHeightDPI",
        "kMDItemResolutionWidthDPI", "kMDItemSubject", "kMDItemTitle"}};
    for (const auto attribute : kMDItemAttributes) {
        if (symbol != attribute) continue;
        const uint64_t string = win32CoreFoundationCreateString(attribute);
        if (string == 0) return false;
        address = allocateSpotlightSlot(symbol, string);
        return address != 0;
    }
    if (symbol == "UCKeyboardLayoutStringMax") {
        address = allocateSpotlightSlot(symbol, 0);
        return address != 0;
    }
    for (const auto& constant : kLaunchServicesStringConstants) {
        if (symbol != constant.first) continue;
        const uint64_t string =
            win32CoreFoundationCreateString(constant.second);
        if (string == 0) return false;
        address = allocateSpotlightSlot(symbol, string);
        return address != 0;
    }
    // CoreServices/UTType.h deprecated kUTType* aliases with the same UTI
    // values as UniformTypeIdentifiers/UTCoreTypes.h.
    static constexpr std::pair<std::string_view, std::string_view>
        kUTTypeStringConstants[] = {
            {"kUTTagClassNSPboardType", "com.apple.nspboard-type"},
            {"kUTTagClassOSType", "com.apple.ostype"},
            {"kUTTypeAppleProtectedMPEG4Audio",
             "com.apple.protected-mpeg-4-audio"},
            {"kUTTypeApplication", "com.apple.application"},
            {"kUTTypeAudiovisualContent", "public.audiovisual-content"},
            {"kUTTypeBMP", "com.microsoft.bmp"},
            {"kUTTypeContent", "public.content"},
            {"kUTTypeDirectory", "public.directory"},
            {"kUTTypeDiskImage", "public.disk-image"},
            {"kUTTypeFileURL", "public.file-url"},
            {"kUTTypeFlatRTFD", "com.apple.flat-rtfd"},
            {"kUTTypeFolder", "public.folder"},
            {"kUTTypeItem", "public.item"},
            {"kUTTypeJPEG2000", "public.jpeg-2000"},
            {"kUTTypeMessage", "public.message"},
            {"kUTTypeMP3", "public.mp3"},
            {"kUTTypeMPEG4Audio", "public.mpeg-4-audio"},
            {"kUTTypePackage", "com.apple.package"},
            {"kUTTypePDF", "com.adobe.pdf"},
            {"kUTTypePICT", "com.apple.pict"},
            {"kUTTypePresentation", "public.presentation"},
            {"kUTTypeRTF", "public.rtf"},
            {"kUTTypeRTFD", "com.apple.rtfd"},
            {"kUTTypeSourceCode", "public.source-code"},
            {"kUTTypeSpreadsheet", "public.spreadsheet"},
            {"kUTTypeSymLink", "public.symlink"},
            {"kUTTypeText", "public.text"},
            {"kUTTypeTraditionalMacPlainText",
             "public.traditional-mac-plain-text"},
            {"kUTTypeUnixExecutable", "public.unix-executable"},
            {"kUTTypeURL", "public.url"},
            {"kUTTypeUTF16ExternalPlainText",
             "public.utf16-external-plain-text"},
            {"kUTTypeUTF16PlainText", "public.utf16-plain-text"},
            {"kUTTypeUTF8PlainText", "public.utf8-plain-text"},
            {"kUTTypeVideo", "public.video"},
            {"kUTTypeWebArchive", "com.apple.webarchive"},
            {"kUTTypeXML", "public.xml"},
        };
    for (const auto& [name, value] : kUTTypeStringConstants) {
        if (symbol != name) continue;
        const uint64_t string = win32CoreFoundationCreateString(value);
        if (string == 0) return false;
        address = allocateSpotlightSlot(symbol, string);
        return address != 0;
    }
    // Apple does not publish the CFString values of the MDQuery notification
    // and update keys, and Mosaic never posts an MDQuery notification, so these
    // slots exist only to keep the importing image linkable. A NULL slot follows
    // AGENTS.md's rule against a name-derived guess.
    constexpr std::string_view kUnverifiedValues[] = {
        "kMDQueryDidFinishNotification", "kMDQueryDidUpdateNotification",
        "kMDQueryUpdateAddedItems", "kMDQueryUpdateChangedItems",
        "kMDQueryUpdateRemovedItems", "kMDQueryHasUpdateNotification",
        "kMDQueryProgressNotification", "kMDQueryResultContentRelevance"};
    if (std::find(std::begin(kUnverifiedValues), std::end(kUnverifiedValues),
                  symbol) == std::end(kUnverifiedValues)) {
        if (symbol.starts_with("_kLS") || symbol.starts_with("kLS")) {
            // Private LaunchServices CFString keys do not have published
            // literal values. Mosaic has no LaunchServices application
            // database, so these constants stay fail-closed NULL slots rather
            // than name-derived guesses.
            address = allocateSpotlightSlot(symbol, 0);
            return address != 0;
        }
        return false;
    }
    address = allocateSpotlightSlot(symbol, 0);
    return address != 0;
}

core::Status bindSpotlightMetadata(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(identity));
    return bindWin32ProviderCall("CoreServices", identity, bridge,
        [symbol](auto& frame) {
            if (symbol == "MDItemCopyAttribute" ||
                symbol == "MDItemCopyAttributes" ||
                symbol == "MDItemCopyAttributesBulk" ||
                symbol == "MDItemCreateWithURL" ||
                symbol == "MDItemCreate" ||
                symbol == "MDQueryGetResultAtIndex" ||
                symbol == "MDQueryGetAttributeValueOfResultAtIndex") {
                // No item or result exists in an empty store.
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "MDItemCopyAttributeNames") {
                const std::array<uint64_t, 0> none{};
                frame.generalPurpose[0] = win32CoreFoundationCreateArray(none);
                return core::Status::ok();
            }
            if (symbol == "_MDItemMarkAsCreated" ||
                symbol == "_MDItemMarkAsModified" ||
                symbol == "_MDItemMarkAsPrinted" ||
                symbol == "_MDItemMarkAsUsedWithURL" ||
                symbol == "_MDQueryProcessUpdates" ||
                symbol == "_MDQuerySetHasUpdateNotification" ||
                symbol == "_MDQuerySetBatchingParameters" ||
                symbol == "_MDQuerySetCreateResultFunction" ||
                symbol == "_MDQuerySetCreateValueFunction" ||
                symbol == "_MDQuerySetDispatchQueue" ||
                symbol == "_MDQuerySetSearchScope" ||
                symbol == "_MDQuerySetSortComparator") {
                // The Spotlight store is empty/disabled; these private
                // metadata/query mutators have no state to update and the
                // item-marking SPIs are void.
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "MDQueryGetResultCount") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "MDQueryCreate" ||
                symbol == "_MDQueryCreateExpr" ||
                symbol == "_MDQueryCreateForItems") {
                // MDQueryRef is a CF object; reusing one immortal CFString
                // keeps CFRetain/CFRelease balanced and the token stable.
                static const uint64_t queryToken =
                    win32CoreFoundationCreateString("MDQuery");
                frame.generalPurpose[0] = queryToken;
                return core::Status::ok();
            }
            if (symbol == "MDQueryExecute") {
                // Executing against an empty (indexing-disabled) store
                // succeeds and yields no results; failing would push callers
                // into error paths for a configuration macOS supports.
                frame.generalPurpose[0] = 1;
                return core::Status::ok();
            }
            if (symbol == "MDQueryCopyValuesOfAttribute") {
                const std::array<uint64_t, 0> none{};
                frame.generalPurpose[0] = win32CoreFoundationCreateArray(none);
                return core::Status::ok();
            }
            if (symbol == "MDQueryGetCountOfResultsWithAttributeValue") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "MDQueryGetIndexOfResult") {
                // kCFNotFound: no query result exists in an empty store.
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            // MDQueryStop, MDQueryEnableUpdates, MDQueryDisableUpdates are void.
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }, guestAddress);
}

core::Status bindLegacyUniformTypeIdentifiers(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(identity));
    return bindWin32ProviderCall("CoreServices", identity, bridge,
        [symbol](auto& frame) -> core::Status {
            if (symbol == "UTTypeEqual") {
                std::string left;
                std::string right;
                const bool both =
                    win32CoreFoundationStringValue(
                        frame, frame.generalPurpose[0], left) &&
                    win32CoreFoundationStringValue(
                        frame, frame.generalPurpose[1], right);
                frame.generalPurpose[0] = both && left == right ? 1U : 0U;
                return core::Status::ok();
            }
            if (symbol == "_UTTypeHash") {
                std::string identifier;
                if (!win32CoreFoundationStringValue(
                        frame, frame.generalPurpose[0], identifier)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                frame.generalPurpose[0] =
                    static_cast<uint64_t>(std::hash<std::string>{}(identifier));
                return core::Status::ok();
            }
            if (symbol == "UTGetOSTypeFromString") {
                std::string text;
                uint32_t value = 0;
                if (win32CoreFoundationStringValue(
                        frame, frame.generalPurpose[0], text) &&
                    text.size() == 4) {
                    value = (static_cast<uint32_t>(static_cast<uint8_t>(text[0])) << 24) |
                            (static_cast<uint32_t>(static_cast<uint8_t>(text[1])) << 16) |
                            (static_cast<uint32_t>(static_cast<uint8_t>(text[2])) << 8) |
                            static_cast<uint32_t>(static_cast<uint8_t>(text[3]));
                }
                frame.generalPurpose[0] = value;
                return core::Status::ok();
            }
            if (symbol == "UTTypeCreateAllIdentifiersForTag") {
                const std::array<uint64_t, 0> none{};
                frame.generalPurpose[0] = win32CoreFoundationCreateArray(none);
                return core::Status::ok();
            }
            if (symbol == "_UTTypeCopyPedigree") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }, guestAddress);
}

}  // namespace

bool isWin32CoreServicesInstallName(std::string_view installName) noexcept {
    const auto slash = installName.find_last_of("/\\");
    const auto base = slash == std::string_view::npos
        ? installName : installName.substr(slash + 1);
    return base == "CoreServices" || base == "MJ" || base == "CarbonCore";
}
core::Status bindWin32CoreServicesProviderSymbol(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress,
    bool& handled) {
    const auto symbol = bareSymbol(symbolName);
    if (spotlightDataSymbol(symbol, guestAddress)) {
        handled = true;
        return core::Status::ok();
    }
    {
        bool classHandled = false;
        auto classStatus = resolveLaunchServicesClassSymbol(
            symbol, guestAddress, classHandled);
        if (!classStatus) return classStatus;
        if (classHandled) { handled = true; return core::Status::ok(); }
    }
    {
        bool mathHandled = false;
        auto mathStatus = bindWin32DarwinMathSymbol(
            "CoreServices", symbolName, bridge, guestAddress, mathHandled);
        if (!mathStatus) return mathStatus;
        if (mathHandled) { handled = true; return core::Status::ok(); }
    }
    handled = true;
    if (symbol == "UCCompareTextDefault")
        return bindCompareTextDefault(symbolName, bridge, guestAddress);
    if (symbol == "UCCreateCollator")
        return bindCreateCollator(symbolName, bridge, guestAddress);
    if (symbol == "UCGetCollationKey")
        return bindGetCollationKey(symbolName, bridge, guestAddress);
    if (symbol == "UCDisposeCollator")
        return bindDisposeCollator(symbolName, bridge, guestAddress);
    if (symbol == "UCKeyTranslate")
        return bindUCKeyTranslate(symbolName, bridge, guestAddress);
    if (symbol == "LSCopyDefaultApplicationURLForURL")
        return bindCopyDefaultApplicationURL(symbolName, bridge, guestAddress);
    if (symbol == "LSFindApplicationForInfo")
        return bindLaunchServicesCalls(symbolName, bridge, guestAddress);
    if (symbol == "_LSCopyApplicationInformation" ||
        symbol == "_LSCopyApplicationInformationItem" ||
        symbol == "_LSCopyMatchingApplicationsWithItems" ||
        symbol == "_LSCopyMetaApplicationInformationItem" ||
        symbol == "_LSCopyFrontApplication" ||
        symbol == "_LSCopyRunningApplicationArray" ||
        symbol == "_LSGetCurrentApplicationASN" ||
        symbol == "_LSOpenURLsWithCompletionHandler" ||
        symbol == "_LSRegisterURLWithOptions" ||
        symbol == "_LSRegisterURL" ||
        symbol == "_LSSetApplicationInformationItem" ||
        symbol == "_LSVersionNumberCompare" ||
        symbol == "LSCopyApplicationURLsForBundleIdentifier" ||
        symbol == "LSCopyApplicationURLsForURL" ||
        symbol == "LSCopyDefaultApplicationURLForContentType" ||
        symbol == "LSOpenCFURLRef" || symbol == "LSOpenFromURLSpec" ||
        symbol == "LSOpenURLsWithRole" || symbol == "LSRegisterURL" ||
        symbol == "UTTypeCreatePreferredIdentifierForTag" ||
        symbol == "UTTypeConformsTo" ||
        symbol == "UTTypeCopyDescription" ||
        symbol == "UTTypeCopyParentIdentifiers" ||
        symbol == "UTTypeCopyPreferredTagWithClass" ||
        symbol == "UTTypeIsDeclared" || symbol == "UTTypeIsDynamic" ||
        symbol == "UTTypeCopyDeclaration" ||
        symbol == "UTCreateStringForOSType" ||
        symbol == "CSBackupIsItemExcluded" ||
        symbol == "CSBackupSetItemExcluded" ||
        symbol == "AESendMessage" || symbol == "AECreateDesc" ||
        symbol == "AEDisposeDesc" || symbol == "AEGetDescData" ||
        symbol == "CreateObjSpecifier" ||
        symbol == "LSSetDefaultHandlerForURLScheme" ||
        symbol == "_UTTypeGetStatus")
        return bindLaunchServicesCalls(symbolName, bridge, guestAddress);
    if (symbol == "FSEventStreamCreate" || symbol == "FSEventStreamStart" ||
        symbol == "FSEventStreamStop" || symbol == "FSEventStreamInvalidate" ||
        symbol == "FSEventStreamRelease" || symbol == "FSEventStreamSetDispatchQueue" ||
        symbol == "FSEventStreamFlushSync" || symbol == "FSEventStreamFlushAsync" ||
        symbol == "FSEventStreamGetLatestEventId" ||
        symbol == "FSEventStreamCopyPathsBeingWatched" ||
        symbol == "FSEventStreamScheduleWithRunLoop" ||
        symbol == "FSEventStreamUnscheduleFromRunLoop" ||
        symbol == "FSEventsGetCurrentEventId")
        return bindFSEventStream(symbolName, bridge, guestAddress);
    if (symbol == "MDItemCopyAttribute" || symbol == "MDItemCopyAttributes" ||
        symbol == "MDItemCopyAttributesBulk" ||
        symbol == "MDItemCreate" || symbol == "MDItemCreateWithURL" ||
        symbol == "MDItemCopyAttributeNames" ||
        symbol == "_MDItemMarkAsCreated" || symbol == "_MDItemMarkAsModified" ||
        symbol == "_MDItemMarkAsPrinted" || symbol == "_MDItemMarkAsUsedWithURL" ||
        symbol == "MDQueryCreate" || symbol == "MDQueryExecute" ||
        symbol == "MDQueryStop" || symbol == "MDQueryEnableUpdates" ||
        symbol == "MDQueryDisableUpdates" ||
        symbol == "MDQueryGetResultCount" ||
        symbol == "MDQueryGetResultAtIndex" ||
        symbol == "MDQueryGetAttributeValueOfResultAtIndex" ||
        symbol == "_MDQueryCreateExpr" || symbol == "_MDQueryCreateForItems" ||
        symbol == "MDQueryCopyValuesOfAttribute" ||
        symbol == "MDQueryGetCountOfResultsWithAttributeValue" ||
        symbol == "MDQueryGetIndexOfResult" ||
        symbol == "_MDQueryProcessUpdates" ||
        symbol == "_MDQuerySetHasUpdateNotification" ||
        symbol == "_MDQuerySetBatchingParameters" ||
        symbol == "_MDQuerySetCreateResultFunction" ||
        symbol == "_MDQuerySetCreateValueFunction" ||
        symbol == "_MDQuerySetDispatchQueue" ||
        symbol == "_MDQuerySetSearchScope" ||
        symbol == "_MDQuerySetSortComparator") {
        return bindSpotlightMetadata(symbolName, bridge, guestAddress);
    }
    if (symbol == "UTTypeEqual" || symbol == "_UTTypeHash" ||
        symbol == "UTGetOSTypeFromString" ||
        symbol == "UTTypeCreateAllIdentifiersForTag" ||
        symbol == "_UTTypeCopyPedigree") {
        return bindLegacyUniformTypeIdentifiers(symbolName, bridge, guestAddress);
    }

    handled = false;
    guestAddress = 0;
    return core::Status::ok();
}

core::Status resolveWin32CoreServicesDataSymbol(
    std::string_view symbolName,
    uint64_t& guestAddress,
    bool& handled) {
    const auto symbol = bareSymbol(symbolName);
    if (spotlightDataSymbol(symbol, guestAddress)) {
        handled = true;
        return core::Status::ok();
    }
    return resolveLaunchServicesClassSymbol(symbol, guestAddress, handled);
}

}  // namespace mosaic::runtime::detail

#endif
