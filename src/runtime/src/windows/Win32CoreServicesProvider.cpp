// Mosaic — CoreServices Unicode collation for translated Darwin guests on Win32.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32CoreServicesProvider.h"

#if defined(_WIN32)

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm>
#include <climits>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <unordered_map>
#include <vector>

#include <mosaic/exec/AArch64HostCallBridge.h>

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
            if (symbol == "FSEventStreamFlushSync") {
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
    slots.emplace(std::string(symbol), address);
    return address;
}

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
    // Apple does not publish the CFString values of the MDQuery notification
    // and update keys, and Mosaic never posts an MDQuery notification, so these
    // slots exist only to keep the importing image linkable. A NULL slot follows
    // AGENTS.md's rule against a name-derived guess.
    constexpr std::string_view kUnverifiedValues[] = {
        "kMDQueryDidFinishNotification", "kMDQueryDidUpdateNotification",
        "kMDQueryUpdateAddedItems", "kMDQueryUpdateChangedItems",
        "kMDQueryUpdateRemovedItems"};
    if (std::find(std::begin(kUnverifiedValues), std::end(kUnverifiedValues),
                  symbol) == std::end(kUnverifiedValues)) {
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
                symbol == "MDQueryGetResultAtIndex" ||
                symbol == "MDQueryGetAttributeValueOfResultAtIndex") {
                // No item or result exists in an empty store.
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "MDQueryGetResultCount") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "MDQueryCreate") {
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
            // MDQueryStop, MDQueryEnableUpdates, MDQueryDisableUpdates are void.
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
    if (symbol == "FSEventStreamCreate" || symbol == "FSEventStreamStart" ||
        symbol == "FSEventStreamStop" || symbol == "FSEventStreamInvalidate" ||
        symbol == "FSEventStreamRelease" || symbol == "FSEventStreamSetDispatchQueue" ||
        symbol == "FSEventStreamFlushSync" || symbol == "FSEventStreamGetLatestEventId" ||
        symbol == "FSEventsGetCurrentEventId")
        return bindFSEventStream(symbolName, bridge, guestAddress);
    if (symbol == "MDItemCopyAttribute" || symbol == "MDItemCopyAttributes" ||
        symbol == "MDItemCopyAttributesBulk" ||
        symbol == "MDQueryCreate" || symbol == "MDQueryExecute" ||
        symbol == "MDQueryStop" || symbol == "MDQueryEnableUpdates" ||
        symbol == "MDQueryDisableUpdates" || symbol == "MDQueryGetResultCount" ||
        symbol == "MDQueryGetResultAtIndex" ||
        symbol == "MDQueryGetAttributeValueOfResultAtIndex")
        return bindSpotlightMetadata(symbolName, bridge, guestAddress);

    handled = false;
    guestAddress = 0;
    return core::Status::ok();
}

core::Status resolveWin32CoreServicesDataSymbol(
    std::string_view symbolName,
    uint64_t& guestAddress,
    bool& handled) {
    handled = spotlightDataSymbol(bareSymbol(symbolName), guestAddress);
    return core::Status::ok();
}

}  // namespace mosaic::runtime::detail

#endif
