// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32LibSystemProvider.h"

#if defined(_WIN32)

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <direct.h>
#include <fcntl.h>
#include <filesystem>
#include <intrin.h>
#include <io.h>
#include <sys/stat.h>
#include <limits>
#include <memory>
#include <new>
#include <mutex>
#include <random>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <ctime>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <mosaic/core/Log.h>
#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/objc/WindowsHostRuntime.h>

#include "Win32GuestDynamicLinker.h"
#include "Win32GuestEnvironment.h"
#include "Win32GuestReturnArena.h"
#include "Win32LibSystemPrimitives.h"
#include "Win32PThreadPolicy.h"
#include "Win32ProviderBridge.h"
#include "Win32ProviderMemory.h"

namespace mosaic::runtime::detail {
namespace {

constexpr uint64_t kStdinToken = 4;
constexpr uint64_t kStdoutToken = 5;
constexpr uint64_t kStderrToken = 2;
constexpr uint32_t kCTypeAlpha = 0x00000100U;
constexpr uint32_t kCTypeControl = 0x00000200U;
constexpr uint32_t kCTypeDigit = 0x00000400U;
constexpr uint32_t kCTypeGraph = 0x00000800U;
constexpr uint32_t kCTypeLower = 0x00001000U;
constexpr uint32_t kCTypePunct = 0x00002000U;
constexpr uint32_t kCTypeSpace = 0x00004000U;
constexpr uint32_t kCTypeUpper = 0x00008000U;
constexpr uint32_t kCTypeXDigit = 0x00010000U;
constexpr uint32_t kCTypeBlank = 0x00020000U;
constexpr uint32_t kCTypePrint = 0x00040000U;

struct DarwinRuneRange { int32_t count = 0; uint32_t padding = 0; uint64_t ranges = 0; };
struct DarwinRuneLocale {
    char magic[8]{}; char encoding[32]{}; uint64_t getRune = 0; uint64_t putRune = 0;
    int32_t invalidRune = 0; uint32_t runetype[256]{}; int32_t mapLower[256]{};
    int32_t mapUpper[256]{}; DarwinRuneRange runetypeExt{}, mapLowerExt{}, mapUpperExt{};
    uint64_t variable = 0; int32_t variableLength = 0; int32_t charClassCount = 0;
    uint64_t charClasses = 0;
};
static_assert(sizeof(DarwinRuneLocale) == 3208);

DarwinRuneLocale makeDefaultRuneLocale() {
    DarwinRuneLocale locale;
    std::memcpy(locale.magic, "RuneMagA", 8);
    std::memcpy(locale.encoding, "NONE", 5);
    locale.invalidRune = 0xfffd;
    for (int c = 0; c < 256; ++c) { locale.mapLower[c] = c; locale.mapUpper[c] = c; }
    for (int c = 0; c < 32; ++c) locale.runetype[c] |= kCTypeControl;
    locale.runetype[127] |= kCTypeControl;
    for (int c : {9, 10, 11, 12, 13, 32}) locale.runetype[c] |= kCTypeSpace;
    locale.runetype[9] |= kCTypeBlank; locale.runetype[32] |= kCTypeBlank;
    for (int c = 32; c <= 126; ++c) locale.runetype[c] |= kCTypePrint;
    for (int c = 33; c <= 126; ++c) locale.runetype[c] |= kCTypeGraph;
    for (int c = '0'; c <= '9'; ++c) locale.runetype[c] |= kCTypeDigit | kCTypeXDigit | uint32_t(c - '0');
    for (int c = 'A'; c <= 'Z'; ++c) { locale.runetype[c] |= kCTypeAlpha | kCTypeUpper; locale.mapLower[c] = c + 32; }
    for (int c = 'a'; c <= 'z'; ++c) { locale.runetype[c] |= kCTypeAlpha | kCTypeLower; locale.mapUpper[c] = c - 32; }
    for (int c = 'A'; c <= 'F'; ++c) locale.runetype[c] |= kCTypeXDigit | uint32_t(c - 'A' + 10);
    for (int c = 'a'; c <= 'f'; ++c) locale.runetype[c] |= kCTypeXDigit | uint32_t(c - 'a' + 10);
    for (int c = 33; c <= 126; ++c) if (!(locale.runetype[c] & (kCTypeAlpha | kCTypeDigit))) locale.runetype[c] |= kCTypePunct;
    return locale;
}
std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}

struct UInt128Value {
    uint64_t low = 0;
    uint64_t high = 0;
};

void negateUInt128(UInt128Value& value) noexcept {
    value.low = ~value.low + 1;
    value.high = ~value.high + (value.low == 0 ? 1 : 0);
}

void unsignedDivMod128(UInt128Value dividend, UInt128Value divisor,
                       UInt128Value& quotient, UInt128Value& remainder) noexcept {
    quotient = {};
    remainder = dividend;
    if (divisor.high == 0) {
        if (divisor.low == 0) return;
        quotient.low = _udiv128(dividend.high, dividend.low, divisor.low,
                                &remainder.low);
        remainder.high = 0;
        return;
    }
    if (dividend.high > divisor.high ||
        (dividend.high == divisor.high && dividend.low >= divisor.low)) {
        quotient = {1, 0};
        const uint64_t borrow = dividend.low < divisor.low ? 1 : 0;
        remainder.low = dividend.low - divisor.low;
        remainder.high = dividend.high - divisor.high - borrow;
    }
}

void signedDivMod128(UInt128Value dividend, UInt128Value divisor,
                     UInt128Value& quotient, UInt128Value& remainder) noexcept {
    const bool negativeQuotient =
        (dividend.high >> 63) != (divisor.high >> 63);
    const bool negativeRemainder = (dividend.high >> 63) != 0;
    if (negativeRemainder) negateUInt128(dividend);
    if ((divisor.high >> 63) != 0) negateUInt128(divisor);
    unsignedDivMod128(dividend, divisor, quotient, remainder);
    if (negativeQuotient) negateUInt128(quotient);
    if (negativeRemainder) negateUInt128(remainder);
}

uint64_t roundedHeapSize(uint64_t size) noexcept {
    if (size == 0) return 16;
    if (size > std::numeric_limits<uint64_t>::max() - 15) return size;
    return (size + 15U) & ~uint64_t{15};
}

uint64_t makeStackGuard() {
    std::random_device random;
    uint64_t value = static_cast<uint64_t>(random()) << 32U;
    value ^= static_cast<uint64_t>(random());
    value ^= static_cast<uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    return value == 0 ? 0x4d6f736169634755ULL : value;
}

core::Status fatalGuest(std::string_view reason) {
    return core::Status::error(core::StatusCode::InternalError,
                               "guest libSystem termination: " + std::string(reason));
}


}  // namespace

struct DarwinTimezoneData {
    int64_t timezoneSecondsWest = 0;
    int32_t daylight = 0;
    int32_t padding = 0;
    std::array<char, 128> standardName{};
    std::array<char, 128> daylightName{};
    std::array<uint64_t, 2> names{};

    void refresh() {
        _tzset();
        long zone = 0;
        if (_get_timezone(&zone) == 0) timezoneSecondsWest = static_cast<int64_t>(zone);
        int daylightValue = 0;
        if (_get_daylight(&daylightValue) == 0) daylight = daylightValue;
        size_t ignored = 0;
        if (_get_tzname(&ignored, standardName.data(), standardName.size(), 0) != 0)
            standardName[0] = '\0';
        if (_get_tzname(&ignored, daylightName.data(), daylightName.size(), 1) != 0)
            daylightName[0] = '\0';
        names[0] = reinterpret_cast<uint64_t>(standardName.data());
        names[1] = reinterpret_cast<uint64_t>(daylightName.data());
    }
};

struct DarwinSockAddrIn {
    uint8_t length = 0;
    uint8_t family = 0;
    uint16_t port = 0;
    uint32_t address = 0;
    std::array<uint8_t, 8> zero{};
};
static_assert(sizeof(DarwinSockAddrIn) == 16);

struct DarwinResolverSortEntry {
    uint32_t address = 0;
    uint32_t mask = 0;
};

struct DarwinResolverState {
    int32_t retrans = 5;
    int32_t retry = 4;
    uint64_t options = 0;
    int32_t nscount = 0;
    std::array<DarwinSockAddrIn, 3> nsaddrList{};
    uint16_t id = 0;
    uint16_t idPadding = 0;
    std::array<uint64_t, 7> dnsrch{};
    std::array<char, 256> defdname{};
    uint64_t pfcode = 0;
    uint8_t ndotsNsort = 1;
    std::array<char, 3> unused{};
    std::array<DarwinResolverSortEntry, 10> sortList{};
    uint64_t qhook = 0;
    uint64_t rhook = 0;
    int32_t resHErrno = 0;
    int32_t vcSock = -1;
    uint32_t flags = 0;
    uint32_t pad = 0;
    std::array<uint8_t, 32> extension{};
    uint64_t randomState = 0;
};
static_assert(sizeof(DarwinResolverState) == 552);
static_assert(offsetof(DarwinResolverState, options) == 8);
static_assert(offsetof(DarwinResolverState, nscount) == 16);
static_assert(offsetof(DarwinResolverState, nsaddrList) == 20);
static_assert(offsetof(DarwinResolverState, id) == 68);
static_assert(offsetof(DarwinResolverState, dnsrch) == 72);
static_assert(offsetof(DarwinResolverState, defdname) == 128);
static_assert(offsetof(DarwinResolverState, pfcode) == 384);
static_assert(offsetof(DarwinResolverState, sortList) == 396);
static_assert(offsetof(DarwinResolverState, qhook) == 480);
static_assert(offsetof(DarwinResolverState, rhook) == 488);
static_assert(offsetof(DarwinResolverState, resHErrno) == 496);
static_assert(offsetof(DarwinResolverState, vcSock) == 500);
static_assert(offsetof(DarwinResolverState, flags) == 504);
static_assert(offsetof(DarwinResolverState, extension) == 512);
static_assert(offsetof(DarwinResolverState, randomState) == 544);

struct SavedJumpContext {
    std::array<uint64_t, 11> calleeSavedGeneralPurpose{};
    std::array<exec::AArch64GuestVector, 8> calleeSavedVectors{};
    uint64_t linkRegister = 0;
    uint64_t stackPointer = 0;
    std::thread::id thread;
};

struct Win32PThreadRecord {
    std::mutex mutex;
    std::thread hostThread;
    uint64_t result = 0;
    core::Status status = core::Status::ok();
    bool finished = false;
    bool detached = false;
    bool joining = false;

    ~Win32PThreadRecord() {
        if (hostThread.joinable()) hostThread.detach();
    }
};

struct Win32PThreadAttr {
    int detachState = 1;
    size_t stackSize = 0;
    // Darwin records a QoS class on the attribute block; Mosaic honours the
    // stored value only as far as its scheduler can (currently it is
    // informational, like the accepted-but-ignored relative priority).
    uint32_t qosClass = 0;
    int relativePriority = 0;
};

struct DispatchToken {
    alignas(16) std::array<uint64_t, 2> value{0, 1};
};

// A Darwin DIR* is an opaque token the guest only passes back to
// `readdir`/`closedir`; it is never dereferenced. `readdir` returns a pointer
// into a per-stream guest buffer, matching Darwin's "valid until the next call
// on the same stream" contract.
struct Win32DirEntry {
    std::string name;
    uint8_t type = 0;
};

struct Win32DirectoryStream {
    std::vector<Win32DirEntry> entries;
    size_t next = 0;
    uint64_t guestBuffer = 0;
};

// Flattened FTS traversal. `fts_read` materializes the next entry into a
// reusable guest block that is valid until the following `fts_read` call.
struct Win32FtsEntry {
    std::string path;
    std::string name;
    uint64_t ino = 0;
    uint64_t dev = 0;
    uint64_t nlink = 0;
    int32_t error = 0;
    uint16_t info = 0;
    int16_t level = 0;
    size_t postIndex = 0;
    bool hasPost = false;
    bool statValid = false;
    struct ::_stat64 hostStat {};
};

struct Win32FtsStream {
    std::vector<Win32FtsEntry> entries;
    size_t next = 0;
    size_t lastReturned = 0;
    bool hasLastReturned = false;
    uint64_t guestBlock = 0;
    size_t guestBlockSize = 0;
};

struct Win32RemovefileState {
    uint64_t confirmCallback = 0;
    uint64_t confirmContext = 0;
    uint64_t errorCallback = 0;
    uint64_t errorContext = 0;
    uint64_t statusCallback = 0;
    uint64_t statusContext = 0;
    uint64_t ftsent = 0;
    int32_t error = 0;
};

struct Win32LibSystemProviderState {
    Win32LibSystemProviderState() : primitivesStatus(primitives.initialize()) {
        xpcErrorDescriptionSlot = reinterpret_cast<uint64_t>(xpcErrorDescriptionText);
        timezoneData.refresh();
        mainThreadId = GetCurrentThreadId();
        constexpr uint64_t kTokenBase = 0x4d4f534149435f44ULL;
        dispatchDataEmpty.value = {kTokenBase | 0x01, 1};
        dispatchDataDestructorFree.value = {kTokenBase | 0x02, 1};
        dispatchDataDestructorMunmap.value = {kTokenBase | 0x03, 1};
        dispatchQueueAttrConcurrent.value = {kTokenBase | 0x04, 1};
        for (size_t index = 0; index < dispatchSourceTypes.size(); ++index) {
            dispatchSourceTypes[index].value = {kTokenBase | (0x10 + index), 1};
        }
        mallocDefaultZone.value = {kTokenBase | 0x40, 1};
        mallocZoneAny.value = {kTokenBase | 0x41, 1};
    }

    std::mutex mutex;
    uint64_t stackGuard = makeStackGuard();
    uint64_t stdinPointer = kStdinToken;
    uint64_t stdoutPointer = kStdoutToken;
    uint64_t stderrPointer = kStderrToken;
    DarwinRuneLocale runeLocale = makeDefaultRuneLocale();
    DarwinTimezoneData timezoneData;
    int32_t mbCurMax = 4;
    uint32_t machTaskSelf = 0x0103U;
    // Stable opaque identity shared by __dispatch_main_q and
    // dispatch_get_main_queue(). Guest code treats dispatch_queue_t as opaque.
    alignas(16) std::array<uint64_t, 8> dispatchMainQueue{
        0x4d4f534149435f51ULL, 1ULL, 0ULL, 0ULL, 0ULL, 0ULL, 0ULL, 0ULL};
    alignas(16) std::array<uint64_t, 8> dispatchGlobalQueue{
        0x4d4f534149435f47ULL, 1ULL, 0ULL, 0ULL, 0ULL, 0ULL, 0ULL, 0ULL};
    alignas(16) std::array<uint64_t, 8> xpcErrorType{
        0x4d4f534149435f58ULL, 1ULL, 0ULL, 0ULL, 0ULL, 0ULL, 0ULL, 0ULL};
    // Opaque identities for the libdispatch data/source constants imported by
    // the Swift runtime. Guests only compare and pass these tokens.
    DispatchToken dispatchDataEmpty{};
    DispatchToken dispatchDataDestructorFree{};
    DispatchToken dispatchDataDestructorMunmap{};
    DispatchToken dispatchQueueAttrConcurrent{};
    std::array<DispatchToken, 11> dispatchSourceTypes{};
    DispatchToken mallocDefaultZone{};
    DispatchToken mallocZoneAny{};
    uint64_t nextDispatchToken = 0x51510001ULL;
    uint64_t nextSignpostId = 1;
    // Darwin `__error()` returns a pointer to this slot. A single process-wide
    // slot is sufficient until the guest observes errno from more than one
    // Swift runtime thread at a time; callers only read it after a failure.
    alignas(64) int errnoValue = 0;
    uint64_t nextPThreadKey = 1;
    std::unordered_map<uint64_t, std::unordered_map<uint64_t, uint64_t>>
        pthreadSpecifics;
    uint64_t argumentCountAddress = 0;
    uint64_t argumentValuesAddress = 0;
    uint64_t machHeaderAddress = 0;
    char** environValue = nullptr;
    const char* programNameValue = nullptr;
    uint32_t mainThreadId = 0;
    std::unordered_map<uint64_t, std::shared_ptr<std::mutex>> unfairLocks;
    std::unordered_map<uint64_t, std::shared_ptr<std::recursive_mutex>>
        unfairRecursiveLocks;
    uint64_t defaultLogToken = 0x4c4f470000000001ULL;
    uint64_t defaultLogSlot = 0x4c4f470000000001ULL;
    char xpcErrorDescriptionText[24] = "XPCErrorDescription";
    uint64_t xpcErrorDescriptionSlot = 0;
    DarwinResolverState resolverState{};
    Win32GuestReturnArena returnArena;
    Win32GuestEnvironment environment;
    Win32LibSystemPrimitives primitives;
    core::Status primitivesStatus;
    std::unordered_map<int, uint64_t> signalHandlers;
    std::unordered_map<uint64_t, SavedJumpContext> jumpContexts;
    std::unordered_map<uint64_t, std::shared_ptr<Win32PThreadRecord>> pthreads;
    std::unordered_map<uint64_t, Win32PThreadAttr> pthreadAttrs;
    std::unordered_map<uint64_t, std::shared_ptr<Win32DirectoryStream>> directories;
    uint64_t nextDirectoryToken = 0x4d4f534149435f64ULL;  // "MOSAIC_d"
    uint64_t errorMessageSlot = 0;
    Win32GuestDynamicLinker dynamicLinker;
    Win32LibCxxAbiState libCxxAbi;
    // vm_page_size is a data symbol on Darwin; arm64 iOS uses 16 KiB pages.
    uint64_t vmPageSizeValue = 16384;
    uint64_t localArchInfoSlot = 0;
    std::unordered_map<uint64_t, Win32FtsStream> ftsStreams;
    uint64_t nextFtsToken = 0x465453000001ULL;
    std::unordered_map<uint64_t, Win32RemovefileState> removefileStates;
    uint64_t nextRemovefileToken = 0x524d464c0001ULL;
    std::unordered_set<uint64_t> cancelledWorkgroups;
    uint64_t timeZoneNamesSlot = 0;
};

Win32LibCxxAbiState& win32LibCxxAbiState(
    const std::shared_ptr<Win32LibSystemProviderState>& state) {
    static Win32LibCxxAbiState fallback;
    if (!state) return fallback;
    return state->libCxxAbi;
}

namespace {


core::Status bindGetEnv(std::string_view identity,
                        exec::AArch64HostCallBridge& bridge,
                        const std::shared_ptr<Win32LibSystemProviderState>& state,
                        uint64_t& guestAddress) {
    return bindWin32ProviderCall("libSystem", identity, bridge,
        [state](auto& frame) {
            std::string name;
            auto status = readGuestCString(frame, frame.generalPurpose[0], name,
                                           "getenv name");
            if (!status) return status;
            std::string value;
            bool found = false;
            status = state->environment.lookup(name, value, found);
            if (!status) return status;
            if (!found) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            uint64_t address = 0;
            status = state->returnArena.store(value, address);
            if (!status) return status;
            frame.generalPurpose[0] = address;
            return core::Status::ok();
        }, guestAddress);
}

core::Status bindFwrite(std::string_view identity,
                        exec::AArch64HostCallBridge& bridge,
                        uint64_t& guestAddress) {
    return bindWin32ProviderCall("libSystem", identity, bridge, [](auto& frame) {
        const uint64_t size64 = frame.generalPurpose[1];
        const uint64_t count64 = frame.generalPurpose[2];
        if (size64 > std::numeric_limits<size_t>::max() ||
            count64 > std::numeric_limits<size_t>::max() ||
            (size64 != 0 && count64 > std::numeric_limits<size_t>::max() / size64)) {
            return core::Status::error(core::StatusCode::InvalidArgument,
                                       "fwrite byte count overflows host size_t");
        }
        const size_t size = static_cast<size_t>(size64);
        const size_t count = static_cast<size_t>(count64);
        const size_t bytes = size * count;
        if (frame.generalPurpose[3] != kStderrToken) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        std::vector<uint8_t> data;
        auto status = copyGuestBytes(frame, frame.generalPurpose[0], bytes, data,
                                     "fwrite buffer");
        if (!status) return status;
        const size_t written = bytes == 0 ? count
            : std::fwrite(data.data(), size, count, stderr);
        std::fflush(stderr);
        frame.generalPurpose[0] = written;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindFprintf(std::string_view identity,
                         exec::AArch64HostCallBridge& bridge,
                         uint64_t& guestAddress) {
    return bindWin32ProviderCall("libSystem", identity, bridge, [](auto& frame) {
        if (frame.generalPurpose[0] != kStderrToken) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        std::string format;
        auto status = readGuestCString(frame, frame.generalPurpose[1], format,
                                       "fprintf format");
        if (!status) return status;
        const size_t written = std::fwrite(format.data(), 1, format.size(), stderr);
        std::fflush(stderr);
        frame.generalPurpose[0] = written;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindSignal(std::string_view identity,
                        exec::AArch64HostCallBridge& bridge,
                        const std::shared_ptr<Win32LibSystemProviderState>& state,
                        uint64_t& guestAddress) {
    return bindWin32ProviderCall("libSystem", identity, bridge,
        [state](auto& frame) {
            const int signalNumber = static_cast<int>(frame.generalPurpose[0]);
            const uint64_t handler = frame.generalPurpose[1];
            std::lock_guard lock(state->mutex);
            const auto existing = state->signalHandlers.find(signalNumber);
            const uint64_t previous = existing == state->signalHandlers.end()
                ? 0 : existing->second;
            state->signalHandlers[signalNumber] = handler;
            frame.generalPurpose[0] = previous;
            return core::Status::ok();
        }, guestAddress);
}

core::Status bindSleep(std::string_view identity,
                       exec::AArch64HostCallBridge& bridge,
                       uint64_t& guestAddress) {
    return bindWin32ProviderCall("libSystem", identity, bridge, [](auto& frame) {
        const uint64_t seconds = frame.generalPurpose[0];
        std::this_thread::sleep_for(std::chrono::seconds(seconds));
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindSetJmp(std::string_view identity,
                        exec::AArch64HostCallBridge& bridge,
                        const std::shared_ptr<Win32LibSystemProviderState>& state,
                        uint64_t& guestAddress) {
    return bindWin32ProviderCall("libSystem", identity, bridge, [state](auto& frame) {
        const uint64_t buffer = frame.generalPurpose[0];
        if (buffer == 0 || writableGuestBytes(frame, buffer, 1) == nullptr) {
            return core::Status::error(core::StatusCode::InvalidArgument,
                                       "setjmp buffer is outside writable guest memory");
        }
        SavedJumpContext saved;
        saved.calleeSavedGeneralPurpose = frame.calleeSavedGeneralPurpose;
        saved.calleeSavedVectors = frame.calleeSavedVectors;
        saved.linkRegister = frame.linkRegister;
        saved.stackPointer = frame.stackPointer;
        saved.thread = std::this_thread::get_id();
        { std::lock_guard lock(state->mutex); state->jumpContexts[buffer] = saved; }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindLongJmp(std::string_view identity,
                         exec::AArch64HostCallBridge& bridge,
                         const std::shared_ptr<Win32LibSystemProviderState>& state,
                         uint64_t& guestAddress) {
    return bindWin32ProviderCall("libSystem", identity, bridge, [state](auto& frame) {
        const uint64_t buffer = frame.generalPurpose[0];
        const uint64_t requestedValue = frame.generalPurpose[1];
        SavedJumpContext saved;
        {
            std::lock_guard lock(state->mutex);
            const auto found = state->jumpContexts.find(buffer);
            if (found == state->jumpContexts.end()) {
                return core::Status::error(core::StatusCode::InvalidArgument,
                                           "longjmp has no matching guest setjmp context");
            }
            saved = found->second;
        }
        if (saved.thread != std::this_thread::get_id()) {
            return core::Status::error(core::StatusCode::InvalidArgument,
                                       "longjmp attempted across host threads");
        }
        frame.calleeSavedGeneralPurpose = saved.calleeSavedGeneralPurpose;
        frame.calleeSavedVectors = saved.calleeSavedVectors;
        frame.stackPointer = saved.stackPointer;
        frame.linkRegister = saved.linkRegister;
        frame.generalPurpose[0] = requestedValue == 0 ? 1 : requestedValue;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindDlopen(std::string_view identity,
                        exec::AArch64HostCallBridge& bridge,
                        const std::shared_ptr<Win32LibSystemProviderState>& state,
                        uint64_t& guestAddress) {
    return bindWin32ProviderCall("libSystem", identity, bridge,
        [state](auto& frame) {
            std::string path;
            auto status = readGuestCString(frame, frame.generalPurpose[0], path,
                                           "dlopen path");
            if (!status) return status;
            Win32GuestDynamicLoader loader;
            status = state->dynamicLinker.snapshot(loader);
            if (!status) return status;
            if (!loader.open) {
                status = state->dynamicLinker.setError("dynamic guest loader is unavailable");
                if (!status) return status;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            uint64_t handle = 0;
            status = loader.open(frame, frame.linkRegister, path,
                                 frame.generalPurpose[1], handle);
            if (!status) {
                // dlerror is consumed by the guest, but most guests render it
                // through a variadic printf path that cannot be reconstructed
                // here; log it so a failed dynamic load still names its cause.
                core::logMessage(core::LogLevel::Warning, "libSystem",
                                 "dlopen(" + path + ") failed: " + status.message);
                auto errorStatus = state->dynamicLinker.setError(status.message);
                if (!errorStatus) return errorStatus;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            frame.generalPurpose[0] = handle;
            return core::Status::ok();
        }, guestAddress);
}

core::Status bindDlsym(std::string_view identity,
                       exec::AArch64HostCallBridge& bridge,
                       const std::shared_ptr<Win32LibSystemProviderState>& state,
                       uint64_t& guestAddress) {
    return bindWin32ProviderCall("libSystem", identity, bridge,
        [state](auto& frame) {
            std::string symbol;
            auto status = readGuestCString(frame, frame.generalPurpose[1], symbol,
                                           "dlsym symbol");
            if (!status) return status;
            Win32GuestDynamicLoader loader;
            status = state->dynamicLinker.snapshot(loader);
            if (!status) return status;
            if (!loader.symbol) {
                status = state->dynamicLinker.setError("dynamic guest symbol resolver is unavailable");
                if (!status) return status;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            uint64_t address = 0;
            status = loader.symbol(frame, frame.generalPurpose[0], symbol, address);
            if (!status) {
                auto errorStatus = state->dynamicLinker.setError(status.message);
                if (!errorStatus) return errorStatus;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            frame.generalPurpose[0] = address;
            return core::Status::ok();
        }, guestAddress);
}

core::Status bindDlerror(std::string_view identity,
                         exec::AArch64HostCallBridge& bridge,
                         const std::shared_ptr<Win32LibSystemProviderState>& state,
                         uint64_t& guestAddress) {
    return bindWin32ProviderCall("libSystem", identity, bridge,
        [state](auto& frame) {
            uint64_t address = 0;
            auto status = state->dynamicLinker.consumeError(address);
            if (!status) return status;
            frame.generalPurpose[0] = address;
            return core::Status::ok();
        }, guestAddress);
}

core::Status bindDlclose(std::string_view identity,
                         exec::AArch64HostCallBridge& bridge,
                         const std::shared_ptr<Win32LibSystemProviderState>& state,
                         uint64_t& guestAddress) {
    return bindWin32ProviderCall("libSystem", identity, bridge,
        [state](auto& frame) {
            Win32GuestDynamicLoader loader;
            auto snapshotStatus = state->dynamicLinker.snapshot(loader);
            if (!snapshotStatus) return snapshotStatus;
            if (!loader.close) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            const auto status = loader.close(frame.generalPurpose[0]);
            if (!status) {
                auto errorStatus = state->dynamicLinker.setError(status.message);
                if (!errorStatus) return errorStatus;
                frame.generalPurpose[0] = static_cast<uint64_t>(-1LL);
                return core::Status::ok();
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }, guestAddress);
}

core::Status bindDyldFindUnwindSections(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t& guestAddress) {
    return bindWin32ProviderCall("libSystem", identity, bridge, [state](auto& frame) {
        Win32GuestDynamicLoader loader;
        auto loaderStatus = state->dynamicLinker.snapshot(loader);
        if (!loaderStatus) return loaderStatus;
        Win32GuestUnwindSections sections;
        if (!loader.unwindSections || !loader.unwindSections(frame.generalPurpose[0], sections)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        auto* output = writableGuestBytes(frame, frame.generalPurpose[1], 5U * sizeof(uint64_t));
        if (output == nullptr) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "dyld unwind output is outside writable guest memory");
        }
        const uint64_t values[5] = {sections.machHeader, sections.dwarfSection,
            sections.dwarfSectionLength, sections.compactUnwindSection,
            sections.compactUnwindSectionLength};
        std::memcpy(output, values, sizeof(values));
        frame.generalPurpose[0] = 1;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindDladdr(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t& guestAddress) {
    return bindWin32ProviderCall("libSystem", identity, bridge, [state](auto& frame) {
        Win32GuestDynamicLoader loader;
        auto loaderStatus = state->dynamicLinker.snapshot(loader);
        if (!loaderStatus) return loaderStatus;
        Win32GuestAddressInfo info;
        if (!loader.addressInfo || !loader.addressInfo(frame.generalPurpose[0], info)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        uint64_t imageName = 0;
        auto arenaStatus = state->returnArena.store(info.imagePath, imageName);
        if (!arenaStatus) return arenaStatus;
        uint64_t symbolName = 0;
        if (!info.symbolName.empty()) {
            arenaStatus = state->returnArena.store(info.symbolName, symbolName);
            if (!arenaStatus) return arenaStatus;
        }
        auto* output = writableGuestBytes(frame, frame.generalPurpose[1], 4U * sizeof(uint64_t));
        if (output == nullptr) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "dladdr output is outside writable guest memory");
        }
        const uint64_t values[4] = {imageName, info.imageBase, symbolName, info.symbolAddress};
        std::memcpy(output, values, sizeof(values));
        frame.generalPurpose[0] = 1;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindDyldRegisterRemoveImage(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t& guestAddress) {
    return bindWin32ProviderCall("libSystem", identity, bridge, [state](auto& frame) {
        return state->dynamicLinker.registerRemoveImageCallback(frame.generalPurpose[0]);
    }, guestAddress);
}

core::Status bindExecve(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t& guestAddress) {
    return bindWin32ProviderCall("libSystem", identity, bridge, [state](auto& frame) {
        std::string path;
        auto status = readGuestCString(frame, frame.generalPurpose[0], path, "execve path");
        if (!status) return status;
        uint64_t argv = 0, envp = 0;
        size_t argc = 0, envc = 0;
        status = state->primitives.cloneCStringVector(
            frame, frame.generalPurpose[1], path, argv, argc);
        if (!status) return status;
        std::vector<std::string> environmentEntries;
        status = state->primitives.cloneCStringVector(
            frame, frame.generalPurpose[2], {}, envp, envc, &environmentEntries);
        if (!status) return status;
        Win32GuestEnvironment::Values nextEnvironment;
        status = Win32GuestEnvironment::parse(environmentEntries, nextEnvironment);
        if (!status) return status;
        (void)envc;
        Win32GuestDynamicLoader loader;
        auto loaderStatus = state->dynamicLinker.snapshot(loader);
        if (!loaderStatus) return loaderStatus;
        if (!loader.execute)
            return core::Status::error(core::StatusCode::Unsupported,
                                       "guest exec handoff is unavailable");
        uint64_t entryPoint = 0;
        status = loader.execute(frame, frame.linkRegister, path, entryPoint);
        if (!status) return status;
        if (entryPoint == 0 || frame.invocationReturnAddress == 0)
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "guest exec handoff has no entry/return address");
        status = state->returnArena.reset();
        if (!status) return status;
        status = state->environment.replace(std::move(nextEnvironment));
        if (!status) return status;
        frame.generalPurpose[0] = static_cast<uint64_t>(argc);
        frame.generalPurpose[1] = argv;
        frame.generalPurpose[2] = envp;
        frame.generalPurpose[3] = 0;
        frame.scratch16 = entryPoint;
        frame.linkRegister = frame.invocationReturnAddress;
        return core::Status::ok();
    }, guestAddress, true);
}

core::Status bindTermination(std::string_view identity,
                             exec::AArch64HostCallBridge& bridge,
                             std::string reason,
                             uint64_t& guestAddress) {
    return bindWin32ProviderCall("libSystem", identity, bridge,
        [reason = std::move(reason)](auto&) {
            return fatalGuest(reason);
        }, guestAddress);
}

core::Status bindAbortReport(std::string_view identity,
                             exec::AArch64HostCallBridge& bridge,
                             uint64_t& guestAddress) {
    return bindWin32ProviderCall("libSystem", identity, bridge, [](auto& frame) {
        std::string format;
        if (frame.generalPurpose[0] != 0) {
            const auto status = readGuestCString(frame, frame.generalPurpose[0], format,
                                                 "abort_report_np format");
            if (!status) return status;
        }
        return fatalGuest(format.empty() ? "abort_report_np" : format);
    }, guestAddress);
}

uint64_t allocateDispatchToken(
    const std::shared_ptr<Win32LibSystemProviderState>& state) {
    std::lock_guard lock(state->mutex);
    return state->nextDispatchToken++;
}

uint64_t blockInvokePointer(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t block) {
    const auto* header = readableGuestBytes(frame, block, 24);
    if (header == nullptr) return 0;
    uint64_t invoke = 0;
    std::memcpy(&invoke, header + 16, sizeof(invoke));
    return invoke;
}

core::Status invokeGuestBlockNow(
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t invoke, uint64_t block) {
    if (invoke == 0 || block == 0) return core::Status::ok();
    Win32GuestDynamicLoader loader;
    const auto status = state->dynamicLinker.snapshot(loader);
    if (!status) return status;
    if (!loader.invokeGuest) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "libSystem dispatch has no translated guest executor");
    }
    uint64_t result = 0;
    return loader.invokeGuest(invoke, block, 0, result);
}

core::Status invokeGuestBlockAsync(
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t invoke, uint64_t block) {
    if (invoke == 0 || block == 0) return core::Status::ok();
    void* copied = objc::copyWindowsBlock(reinterpret_cast<const void*>(block));
    const uint64_t argument = reinterpret_cast<uint64_t>(copied);
    if (copied != nullptr) {
        try {
            std::thread([state, invoke, argument] {
                (void)invokeGuestBlockNow(state, invoke, argument);
                objc::releaseWindowsBlock(reinterpret_cast<const void*>(argument));
            }).detach();
            return core::Status::ok();
        } catch (const std::system_error&) {
            objc::releaseWindowsBlock(copied);
        }
    }
    return invokeGuestBlockNow(state, invoke, block);
}

core::Status bindDispatch(std::string_view identity,
                          exec::AArch64HostCallBridge& bridge,
                          const std::shared_ptr<Win32LibSystemProviderState>& state,
                          uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(identity));
    return bindWin32ProviderCall("libSystem", identity, bridge,
        [state, symbol](auto& frame) -> core::Status {
            if (symbol == "dispatch_get_global_queue") {
                frame.generalPurpose[0] =
                    reinterpret_cast<uint64_t>(state->dispatchGlobalQueue.data());
                return core::Status::ok();
            }
            if (symbol == "dispatch_queue_create") {
                frame.generalPurpose[0] = allocateDispatchToken(state);
                return core::Status::ok();
            }
            if (symbol == "dispatch_group_create") {
                frame.generalPurpose[0] = allocateDispatchToken(state);
                return core::Status::ok();
            }
            if (symbol == "dispatch_group_wait" || symbol == "dispatch_semaphore_wait") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "dispatch_time" || symbol == "dispatch_walltime") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "dispatch_group_async" || symbol == "dispatch_group_notify") {
                const uint64_t block = frame.generalPurpose[2];
                return invokeGuestBlockNow(
                    state, blockInvokePointer(frame, block), block);
            }
            if (symbol == "dispatch_async" || symbol == "dispatch_sync") {
                const uint64_t block = frame.generalPurpose[1];
                const uint64_t invoke = blockInvokePointer(frame, block);
                return symbol == "dispatch_async"
                    ? invokeGuestBlockAsync(state, invoke, block)
                    : invokeGuestBlockNow(state, invoke, block);
            }
            if (symbol == "dispatch_async_f" || symbol == "dispatch_sync_f") {
                const uint64_t function = frame.generalPurpose[1];
                const uint64_t context = frame.generalPurpose[2];
                return symbol == "dispatch_async_f"
                    ? invokeGuestBlockAsync(state, function, context)
                    : invokeGuestBlockNow(state, function, context);
            }
            if (symbol == "dispatch_once") {
                const uint64_t predicate = frame.generalPurpose[0];
                const uint64_t block = frame.generalPurpose[1];
                auto* once = readableGuestBytes(frame, predicate, sizeof(uint64_t));
                if (once == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "dispatch_once predicate is unmapped");
                }
                uint64_t value = 0;
                std::memcpy(&value, once, sizeof(value));
                if (value != 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                auto status = invokeGuestBlockNow(
                    state, blockInvokePointer(frame, block), block);
                if (!status) return status;
                auto* writable = writableGuestBytes(frame, predicate, sizeof(uint64_t));
                if (writable == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "dispatch_once predicate is not writable");
                }
                const uint64_t completed = 1;
                std::memcpy(writable, &completed, sizeof(completed));
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "dispatch_group_enter" || symbol == "dispatch_group_leave" ||
                symbol == "dispatch_suspend" || symbol == "dispatch_resume" ||
                symbol == "dispatch_release" || symbol == "dispatch_retain") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }, guestAddress);
}

core::Status bindOsLog(std::string_view identity,
                       exec::AArch64HostCallBridge& bridge,
                       const std::shared_ptr<Win32LibSystemProviderState>& state,
                       uint64_t& guestAddress) {
    std::string symbol(bareSymbol(identity));
    if (!symbol.empty() && symbol.front() == '_') symbol.erase(symbol.begin());
    return bindWin32ProviderCall("libSystem", identity, bridge,
        [state, symbol](auto& frame) -> core::Status {
            if (symbol == "os_log_create") {
                frame.generalPurpose[0] = allocateDispatchToken(state);
                return core::Status::ok();
            }
            if (symbol == "os_log_type_enabled") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "os_variant_has_internal_content") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "os_variant_is_darwinos") {
                frame.generalPurpose[0] = 1;
                return core::Status::ok();
            }
            if (symbol.starts_with("os_log_") && symbol.ends_with("_impl")) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }, guestAddress);
}

core::Status bindXpc(std::string_view identity,
                     exec::AArch64HostCallBridge& bridge,
                     const std::shared_ptr<Win32LibSystemProviderState>& state,
                     uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(identity));
    return bindWin32ProviderCall("libSystem", identity, bridge,
        [state, symbol](auto& frame) -> core::Status {
            if (symbol == "xpc_connection_create" ||
                symbol == "xpc_connection_create_mach_service" ||
                symbol == "xpc_connection_create_from_endpoint") {
                frame.generalPurpose[0] = allocateDispatchToken(state);
                return core::Status::ok();
            }
            if (symbol == "xpc_dictionary_create" ||
                symbol == "xpc_dictionary_create_reply" ||
                symbol == "xpc_array_create") {
                frame.generalPurpose[0] = allocateDispatchToken(state);
                return core::Status::ok();
            }
            if (symbol == "xpc_get_type") {
                frame.generalPurpose[0] =
                    reinterpret_cast<uint64_t>(state->xpcErrorType.data());
                return core::Status::ok();
            }
            if (symbol == "xpc_dictionary_get_string") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "xpc_dictionary_get_bool" ||
                symbol == "xpc_dictionary_get_int64" ||
                symbol == "xpc_dictionary_get_uint64") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "xpc_retain") {
                return core::Status::ok();
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }, guestAddress);
}

}  // namespace
std::shared_ptr<Win32LibSystemProviderState>
makeWin32LibSystemProviderState() {
    return std::make_shared<Win32LibSystemProviderState>();
}

Win32LibSystemProviderData win32LibSystemProviderData(
    const std::shared_ptr<Win32LibSystemProviderState>& state) noexcept {
    Win32LibSystemProviderData data;
    if (!state) return data;
    data.stackGuardAddress = reinterpret_cast<uint64_t>(&state->stackGuard);
    data.stdinPointerAddress = reinterpret_cast<uint64_t>(&state->stdinPointer);
    data.stdoutPointerAddress = reinterpret_cast<uint64_t>(&state->stdoutPointer);
    data.stderrPointerAddress = reinterpret_cast<uint64_t>(&state->stderrPointer);
    data.returnArenaAddress = state->returnArena.address();
    data.returnArenaSize = state->returnArena.size();
    data.loaderErrorAddress = state->dynamicLinker.errorAddress();
    data.loaderErrorSize = state->dynamicLinker.errorSize();
    if (state->primitivesStatus) {
        data.heapAddress = state->primitives.heapAddress();
        data.heapSize = state->primitives.heapSize();
    }
    data.runeLocaleAddress = reinterpret_cast<uint64_t>(&state->runeLocale);
    data.runeLocaleSize = sizeof(state->runeLocale);
    data.timezoneDataAddress = reinterpret_cast<uint64_t>(&state->timezoneData);
    data.timezoneDataSize = sizeof(state->timezoneData);
    data.mbCurMaxAddress = reinterpret_cast<uint64_t>(&state->mbCurMax);
    data.mbCurMaxSize = sizeof(state->mbCurMax);
    data.machTaskSelfAddress = reinterpret_cast<uint64_t>(&state->machTaskSelf);
    data.machTaskSelfSize = sizeof(state->machTaskSelf);
    data.dispatchMainQueueAddress =
        reinterpret_cast<uint64_t>(state->dispatchMainQueue.data());
    data.dispatchMainQueueSize = sizeof(state->dispatchMainQueue);
    data.environAddress = reinterpret_cast<uint64_t>(&state->environValue);
    data.environSize = sizeof(state->environValue);
    data.prognameAddress = reinterpret_cast<uint64_t>(&state->programNameValue);
    data.prognameSize = sizeof(state->programNameValue);
    data.errnoAddress = reinterpret_cast<uint64_t>(&state->errnoValue);
    data.errnoSize = sizeof(state->errnoValue);
    data.resolverStateAddress = reinterpret_cast<uint64_t>(&state->resolverState);
    data.resolverStateSize = sizeof(state->resolverState);
    data.vmPageSizeAddress = reinterpret_cast<uint64_t>(&state->vmPageSizeValue);
    data.vmPageSizeSize = sizeof(state->vmPageSizeValue);
    return data;
}

void configureWin32LibSystemProcessInfo(
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    int* argumentCount, const char*** argumentValues, char** environment,
    const char* programName, const void* machHeader) noexcept {
    if (!state) return;
    std::lock_guard lock(state->mutex);
    state->argumentCountAddress = reinterpret_cast<uint64_t>(argumentCount);
    state->argumentValuesAddress = reinterpret_cast<uint64_t>(argumentValues);
    state->environValue = environment;
    state->programNameValue = programName;
    state->machHeaderAddress = reinterpret_cast<uint64_t>(machHeader);
}

core::Status configureWin32LibSystemDynamicLoader(
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    Win32GuestDynamicLoader loader) {
    if (!state) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "libSystem provider state is unavailable");
    }
    return state->dynamicLinker.configure(std::move(loader));
}

core::Status invokeWin32GuestFunctionArgs(
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t function, const std::array<uint64_t, 8>& arguments,
    size_t argumentCount, uint64_t& result) {
    if (!state) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "libSystem provider state is unavailable");
    }
    if (function == 0) return core::Status::ok();
    if (argumentCount > arguments.size()) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "guest callback argument count is too large");
    }
    Win32GuestDynamicLoader loader;
    const auto status = state->dynamicLinker.snapshot(loader);
    if (!status) return status;
    if (!loader.invokeGuestArgs) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "guest callback has no translated guest executor");
    }
    return loader.invokeGuestArgs(function, arguments, argumentCount, 0, result);
}

core::Status invokeWin32GuestFunction(
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t function, uint64_t argument, uint64_t& result) {
    std::array<uint64_t, 8> arguments{};
    arguments[0] = argument;
    return invokeWin32GuestFunctionArgs(state, function, arguments, 1, result);
}

bool isWin32LibSystemInstallName(std::string_view installName) noexcept {
    const auto slash = installName.find_last_of("/\\");
    const auto base = slash == std::string_view::npos
        ? installName : installName.substr(slash + 1);
    return base == "libSystem.B.dylib" || base == "libSystem.dylib" ||
           base == "libresolv.9.dylib" || base == "libresolv.dylib" ||
           base == "libresolv" || base == "MSys";
}

uint64_t win32LibSystemAllocateGuestMemory(
    const std::shared_ptr<Win32LibSystemProviderState>& state, size_t size,
    size_t alignment) {
    if (!state) return 0;
    return state->primitives.allocateGuestMemory(size, alignment);
}

bool win32LibSystemReleaseGuestMemory(
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t address) {
    if (!state || address == 0) return false;
    return state->primitives.releaseGuestMemory(address);
}
core::Status bindWin32LibSystemLazyTrap(
    std::string_view symbolName, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress) {
    const std::string identity(symbolName);
    return bridge.bind(identity, [identity](auto&) {
        return core::Status::error(core::StatusCode::Unsupported,
            "unimplemented lazy libSystem symbol invoked: " + identity);
    }, guestAddress);
}

core::Status bindCxaAtExit(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t& guestAddress) {
    return bindWin32ProviderCall("libSystem", identity, bridge, [state](auto& frame) {
        Win32GuestDynamicLoader loader;
        auto snapshotStatus = state->dynamicLinker.snapshot(loader);
        if (!snapshotStatus) return snapshotStatus;
        if (!loader.atExit) {
            frame.generalPurpose[0] = 1;
            return core::Status::ok();
        }
        const auto status = loader.atExit(
            frame.generalPurpose[0], frame.generalPurpose[1], frame.generalPurpose[2]);
        frame.generalPurpose[0] = status ? 0 : 1;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindPThreadCreate(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t& guestAddress) {
    return bindWin32ProviderCall("libSystem", identity, bridge, [state](auto& frame) {
        constexpr int kEINVAL = 22;
        constexpr int kEAGAIN = 35;
        const uint64_t threadOut = frame.generalPurpose[0];
        const uint64_t attr = frame.generalPurpose[1];
        const uint64_t startRoutine = frame.generalPurpose[2];
        const uint64_t argument = frame.generalPurpose[3];
        auto* output = writableGuestBytes(frame, threadOut, sizeof(uint64_t));
        if (output == nullptr || startRoutine == 0) {
            frame.generalPurpose[0] = kEINVAL;
            return core::Status::ok();
        }

        Win32GuestDynamicLoader loader;
        auto loaderStatus = state->dynamicLinker.snapshot(loader);
        if (!loaderStatus) return loaderStatus;
        Win32PThreadAttr attributes;
        if (attr != 0) {
            std::lock_guard lock(state->mutex);
            const auto found = state->pthreadAttrs.find(attr);
            if (found == state->pthreadAttrs.end()) {
                frame.generalPurpose[0] = kEINVAL;
                return core::Status::ok();
            }
            attributes = found->second;
        }
        if (!loader.invokeGuest) {
            frame.generalPurpose[0] = kEAGAIN;
            return core::Status::ok();
        }

        std::shared_ptr<Win32PThreadRecord> record;
        try {
            record = std::make_shared<Win32PThreadRecord>();
        } catch (const std::bad_alloc&) {
            frame.generalPurpose[0] = kEAGAIN;
            return core::Status::ok();
        }
        record->detached = attributes.detachState == 2;
        const bool initiallyDetached = record->detached;
        const uint64_t token = state->primitives.allocateThreadToken();
        if (token == 0) {
            frame.generalPurpose[0] = kEAGAIN;
            return core::Status::ok();
        }
        try {
            std::lock_guard lock(state->mutex);
            if (state->pthreads.size() >= kMaximumPThreadRecords ||
                !state->pthreads.emplace(token, record).second) {
                frame.generalPurpose[0] = kEAGAIN;
                return core::Status::ok();
            }
        } catch (const std::bad_alloc&) {
            frame.generalPurpose[0] = kEAGAIN;
            return core::Status::ok();
        } catch (const std::length_error&) {
            frame.generalPurpose[0] = kEAGAIN;
            return core::Status::ok();
        }

        try {
            record->hostThread = std::thread([state, record, token, loader, attributes,
                                              startRoutine, argument]() mutable {
                state->primitives.adoptCurrentThreadToken(token);
                uint64_t result = 0;
                const auto status = loader.invokeGuest(
                    startRoutine, argument, attributes.stackSize, result);
                bool detached = false;
                {
                    std::lock_guard lock(record->mutex);
                    record->result = result;
                    record->status = status;
                    record->finished = true;
                    detached = record->detached;
                }
                if (detached) {
                    std::lock_guard lock(state->mutex);
                    const auto found = state->pthreads.find(token);
                    if (found != state->pthreads.end() && found->second == record)
                        state->pthreads.erase(found);
                }
            });
            if (initiallyDetached) record->hostThread.detach();
        } catch (const std::system_error&) {
            std::lock_guard lock(state->mutex);
            const auto found = state->pthreads.find(token);
            if (found != state->pthreads.end() && found->second == record)
                state->pthreads.erase(found);
            frame.generalPurpose[0] = kEAGAIN;
            return core::Status::ok();
        }
        std::memcpy(output, &token, sizeof(token));
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindPThreadJoin(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t& guestAddress) {
    return bindWin32ProviderCall("libSystem", identity, bridge, [state](auto& frame) {
        constexpr int kESRCH = 3;
        constexpr int kEDEADLK = 11;
        constexpr int kEINVAL = 22;
        const uint64_t token = frame.generalPurpose[0];
        uint8_t* output = nullptr;
        if (frame.generalPurpose[1] != 0) {
            output = writableGuestBytes(frame, frame.generalPurpose[1], sizeof(uint64_t));
            if (output == nullptr) {
                frame.generalPurpose[0] = kEINVAL;
                return core::Status::ok();
            }
        }

        std::shared_ptr<Win32PThreadRecord> record;
        {
            std::lock_guard lock(state->mutex);
            const auto found = state->pthreads.find(token);
            if (found == state->pthreads.end()) {
                frame.generalPurpose[0] = kESRCH;
                return core::Status::ok();
            }
            record = found->second;
        }
        {
            std::lock_guard lock(record->mutex);
            if (record->detached || record->joining || !record->hostThread.joinable()) {
                frame.generalPurpose[0] = kEINVAL;
                return core::Status::ok();
            }
            if (record->hostThread.get_id() == std::this_thread::get_id()) {
                frame.generalPurpose[0] = kEDEADLK;
                return core::Status::ok();
            }
            record->joining = true;
        }
        try {
            record->hostThread.join();
        } catch (const std::system_error&) {
            std::lock_guard lock(record->mutex);
            record->joining = false;
            frame.generalPurpose[0] = kEINVAL;
            return core::Status::ok();
        }
        if (output != nullptr) std::memcpy(output, &record->result, sizeof(record->result));
        {
            std::lock_guard lock(state->mutex);
            const auto found = state->pthreads.find(token);
            if (found != state->pthreads.end() && found->second == record)
                state->pthreads.erase(found);
        }
        frame.generalPurpose[0] = record->status ? 0 : kEINVAL;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindPThreadDetach(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t& guestAddress) {
    return bindWin32ProviderCall("libSystem", identity, bridge, [state](auto& frame) {
        constexpr int kESRCH = 3;
        constexpr int kEINVAL = 22;
        const uint64_t token = frame.generalPurpose[0];
        std::shared_ptr<Win32PThreadRecord> record;
        {
            std::lock_guard lock(state->mutex);
            const auto found = state->pthreads.find(token);
            if (found == state->pthreads.end()) {
                frame.generalPurpose[0] = kESRCH;
                return core::Status::ok();
            }
            record = found->second;
        }
        bool finished = false;
        {
            std::lock_guard lock(record->mutex);
            if (record->detached || record->joining || !record->hostThread.joinable()) {
                frame.generalPurpose[0] = kEINVAL;
                return core::Status::ok();
            }
            try {
                record->hostThread.detach();
            } catch (const std::system_error&) {
                frame.generalPurpose[0] = kEINVAL;
                return core::Status::ok();
            }
            record->detached = true;
            finished = record->finished;
        }
        if (finished) {
            std::lock_guard lock(state->mutex);
            const auto found = state->pthreads.find(token);
            if (found != state->pthreads.end() && found->second == record)
                state->pthreads.erase(found);
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindPThreadAttr(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(identity));
    return bindWin32ProviderCall("libSystem", identity, bridge, [state, symbol](auto& frame) {
        constexpr int kENOMEM = 12;
        constexpr int kEINVAL = 22;
        const uint64_t attr = frame.generalPurpose[0];
        if (attr == 0 || writableGuestBytes(frame, attr, 1) == nullptr) {
            frame.generalPurpose[0] = kEINVAL;
            return core::Status::ok();
        }
        std::lock_guard lock(state->mutex);
        if (symbol == "pthread_attr_init") {
            if (state->pthreadAttrs.find(attr) == state->pthreadAttrs.end() &&
                state->pthreadAttrs.size() >= kMaximumPThreadAttributes) {
                frame.generalPurpose[0] = kENOMEM;
                return core::Status::ok();
            }
            try {
                state->pthreadAttrs.insert_or_assign(attr, Win32PThreadAttr{});
            } catch (const std::bad_alloc&) {
                frame.generalPurpose[0] = kENOMEM;
                return core::Status::ok();
            } catch (const std::length_error&) {
                frame.generalPurpose[0] = kENOMEM;
                return core::Status::ok();
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (symbol == "pthread_attr_destroy") {
            frame.generalPurpose[0] = state->pthreadAttrs.erase(attr) ? 0 : kEINVAL;
            return core::Status::ok();
        }
        auto found = state->pthreadAttrs.find(attr);
        if (found == state->pthreadAttrs.end()) {
            frame.generalPurpose[0] = kEINVAL;
            return core::Status::ok();
        }
        if (symbol == "pthread_attr_setdetachstate") {
            const int value = static_cast<int>(frame.generalPurpose[1]);
            if (value != 1 && value != 2) {
                frame.generalPurpose[0] = kEINVAL;
                return core::Status::ok();
            }
            found->second.detachState = value;
        } else if (symbol == "pthread_attr_setstacksize") {
            const uint64_t requested = frame.generalPurpose[1];
            if (requested > kMaximumPThreadStackBytes ||
                requested > std::numeric_limits<size_t>::max()) {
                frame.generalPurpose[0] = kEINVAL;
                return core::Status::ok();
            }
            found->second.stackSize = static_cast<size_t>(requested);
        } else if (symbol == "pthread_attr_set_qos_class_np") {
            // Darwin's QoS class is an advisory scheduling attribute. The value
            // is recorded so a later thread start can observe it; the host
            // scheduler has no equivalent class today.
            found->second.qosClass = static_cast<uint32_t>(frame.generalPurpose[1]);
            found->second.relativePriority =
                static_cast<int>(frame.generalPurpose[2]);
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindResolverInit(std::string_view identity,
                                exec::AArch64HostCallBridge& bridge,
                                uint64_t& guestAddress) {
    return bindWin32ProviderCall("libresolv", identity, bridge, [](auto& frame) {
        auto* destination = writableGuestBytes(
            frame, frame.generalPurpose[0], sizeof(DarwinResolverState));
        if (destination == nullptr) {
            return core::Status::error(core::StatusCode::InvalidArgument,
                                       "res_9_ninit state is outside writable guest memory");
        }
        const DarwinResolverState initialized{};
        std::memcpy(destination, &initialized, sizeof(initialized));
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindResolverClose(std::string_view identity,
                               exec::AArch64HostCallBridge& bridge,
                               uint64_t& guestAddress) {
    return bindWin32ProviderCall("libresolv", identity, bridge, [](auto& frame) {
        auto* destination = writableGuestBytes(
            frame, frame.generalPurpose[0], sizeof(DarwinResolverState));
        if (destination == nullptr) {
            return core::Status::error(core::StatusCode::InvalidArgument,
                                       "res_9_nclose state is outside writable guest memory");
        }
        auto* state = reinterpret_cast<DarwinResolverState*>(destination);
        state->vcSock = -1;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindResolverSetServers(std::string_view identity,
                                    exec::AArch64HostCallBridge& bridge,
                                    uint64_t& guestAddress) {
    return bindWin32ProviderCall("libresolv", identity, bridge, [](auto& frame) {
        auto* destination = writableGuestBytes(
            frame, frame.generalPurpose[0], sizeof(DarwinResolverState));
        if (destination == nullptr) {
            return core::Status::error(core::StatusCode::InvalidArgument,
                                       "res_9_setservers state is outside writable guest memory");
        }
        // The resolver server list uses Darwin's 128-byte res_sockaddr_union.
        // Keep the state initialized but do not reinterpret it as WinSock storage.
        auto* state = reinterpret_cast<DarwinResolverState*>(destination);
        state->nscount = 0;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindResolverUnsupported(std::string_view identity,
                                     exec::AArch64HostCallBridge& bridge,
                                     uint64_t& guestAddress) {
    const std::string symbol(identity);
    return bindWin32ProviderCall("libresolv", identity, bridge, [symbol](auto&) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Win32 DNS resolver backend is not implemented for " + symbol);
    }, guestAddress);
}

core::Status bindNetworkUnsupported(std::string_view identity,
                                    exec::AArch64HostCallBridge& bridge,
                                    uint64_t& guestAddress) {
    const std::string symbol(identity);
    return bindWin32ProviderCall("libSystem", identity, bridge, [symbol](auto&) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Win32 Darwin socket adapter is not implemented for " + symbol);
    }, guestAddress);
}

FILE* hostStream(uint64_t token) noexcept {
    switch (token) {
        case kStdinToken: return stdin;
        case kStdoutToken: return stdout;
        case kStderrToken: return stderr;
        default: return reinterpret_cast<FILE*>(token);
    }
}

bool standardStream(uint64_t token) noexcept {
    return token == kStdinToken || token == kStdoutToken || token == kStderrToken;
}

void setDarwinErrno(const std::shared_ptr<Win32LibSystemProviderState>& state,
                    int value) noexcept {
    if (state) state->errnoValue = value;
}

core::Status readGuestTimespec(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t address,
    int64_t& seconds, int64_t& nanoseconds) {
    const auto* bytes = readableGuestBytes(frame, address, 2 * sizeof(int64_t));
    if (bytes == nullptr) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "timespec is outside readable guest memory");
    }
    std::memcpy(&seconds, bytes, sizeof(seconds));
    std::memcpy(&nanoseconds, bytes + sizeof(int64_t), sizeof(nanoseconds));
    return core::Status::ok();
}

bool writeGuestTimespec(const exec::AArch64GuestServiceCallFrame& frame,
                        uint64_t address, int64_t seconds,
                        int64_t nanoseconds) noexcept {
    if (address == 0) return true;
    auto* bytes = writableGuestBytes(frame, address, 2 * sizeof(int64_t));
    if (bytes == nullptr) return false;
    std::memcpy(bytes, &seconds, sizeof(seconds));
    std::memcpy(bytes + sizeof(int64_t), &nanoseconds, sizeof(nanoseconds));
    return true;
}

core::Status bindClockSymbols(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress) {
    const std::string symbol(identity);
    return bindWin32ProviderCall("libSystem", identity, bridge,
        [symbol](auto& frame) {
            if (symbol == "clock_getres") {
                if (!writeGuestTimespec(frame, frame.generalPurpose[1], 0, 1000)) {
                    frame.generalPurpose[0] = 14;  // EFAULT
                    return core::Status::ok();
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            const int clockId = static_cast<int>(frame.generalPurpose[0]);
            int64_t seconds = 0;
            int64_t nanoseconds = 0;
            if (clockId == 0) {  // CLOCK_REALTIME
                const auto sinceEpoch =
                    std::chrono::system_clock::now().time_since_epoch();
                seconds = std::chrono::duration_cast<std::chrono::seconds>(
                              sinceEpoch).count();
                nanoseconds = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                  sinceEpoch - std::chrono::seconds(seconds)).count();
            } else {
                const auto sinceBoot =
                    std::chrono::steady_clock::now().time_since_epoch();
                seconds = std::chrono::duration_cast<std::chrono::seconds>(
                              sinceBoot).count();
                nanoseconds = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                  sinceBoot - std::chrono::seconds(seconds)).count();
            }
            if (!writeGuestTimespec(frame, frame.generalPurpose[1], seconds,
                                    nanoseconds)) {
                frame.generalPurpose[0] = 14;  // EFAULT
                return core::Status::ok();
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }, guestAddress);
}

core::Status bindNanosleep(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress) {
    return bindWin32ProviderCall("libSystem", identity, bridge,
        [](auto& frame) {
            int64_t seconds = 0;
            int64_t nanoseconds = 0;
            auto status = readGuestTimespec(frame, frame.generalPurpose[0],
                                            seconds, nanoseconds);
            if (!status) return status;
            if (seconds < 0 || nanoseconds < 0 || nanoseconds >= 1000000000LL) {
                frame.generalPurpose[0] = 22;  // EINVAL
                return core::Status::ok();
            }
            const auto requested = std::chrono::seconds(seconds) +
                                   std::chrono::nanoseconds(nanoseconds);
            if (requested > std::chrono::hours(24)) {
                frame.generalPurpose[0] = 22;  // EINVAL
                return core::Status::ok();
            }
            std::this_thread::sleep_for(requested);
            if (!writeGuestTimespec(frame, frame.generalPurpose[1], 0, 0)) {
                frame.generalPurpose[0] = 14;  // EFAULT
                return core::Status::ok();
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }, guestAddress);
}

core::Status bindStrtol(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t& guestAddress) {
    const std::string symbol(identity);
    return bindWin32ProviderCall("libSystem", identity, bridge,
        [state, symbol](auto& frame) {
            const uint64_t textAddress = frame.generalPurpose[0];
            const uint64_t endSlotAddress = frame.generalPurpose[1];
            std::string text;
            auto status = readGuestCString(frame, textAddress, text,
                                           "strtol input");
            if (!status) return status;
            const int base = static_cast<int>(frame.generalPurpose[2]);
            char* end = nullptr;
            errno = 0;
            if (symbol == "strtold_l") {
                const long double parsed = std::strtold(text.c_str(), &end);
                double narrowed = static_cast<double>(parsed);
                std::memcpy(&frame.vectors[0][0], &narrowed, sizeof(narrowed));
                frame.vectors[0][1] = 0;
            } else {
                const long long value = std::strtoll(text.c_str(), &end, base);
                frame.generalPurpose[0] = static_cast<uint64_t>(value);
            }
            if (endSlotAddress != 0) {
                const size_t consumed =
                    end == nullptr ? 0 : static_cast<size_t>(end - text.c_str());
                if (consumed > text.size()) {
                    return core::Status::error(
                        core::StatusCode::IntegrityFailure,
                        "strtol consumed more characters than the guest string");
                }
                auto* slot = writableGuestBytes(frame, endSlotAddress,
                                                sizeof(uint64_t));
                if (slot == nullptr) {
                    return core::Status::error(
                        core::StatusCode::InvalidFormat,
                        "strtol end pointer slot is unmapped");
                }
                const uint64_t endAddress = textAddress + consumed;
                std::memcpy(slot, &endAddress, sizeof(endAddress));
            }
            setDarwinErrno(state, errno);
            return core::Status::ok();
        }, guestAddress);
}

core::Status bindStdioFile(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t& guestAddress) {
    const std::string symbol(identity);
    return bindWin32ProviderCall("libSystem", identity, bridge,
        [state, symbol](auto& frame) {
            if (symbol == "fopen") {
                std::string path;
                auto status = readGuestCString(frame, frame.generalPurpose[0],
                                               path, "fopen path");
                if (!status) return status;
                std::string mode;
                status = readGuestCString(frame, frame.generalPurpose[1], mode,
                                          "fopen mode");
                if (!status) return status;
                FILE* stream = std::fopen(path.c_str(), mode.c_str());
                if (stream == nullptr) {
                    setDarwinErrno(state, 2);  // ENOENT
                    frame.generalPurpose[0] = 0;
                } else {
                    frame.generalPurpose[0] =
                        reinterpret_cast<uint64_t>(stream);
                }
                return core::Status::ok();
            }
            if (symbol == "fclose") {
                const uint64_t token = frame.generalPurpose[0];
                if (token == 0 || standardStream(token)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const int result = std::fclose(hostStream(token));
                if (result != 0) setDarwinErrno(state, 5);  // EIO
                frame.generalPurpose[0] = result == 0 ? 0 : ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol == "fread") {
                const uint64_t buffer = frame.generalPurpose[0];
                const uint64_t size = frame.generalPurpose[1];
                const uint64_t count = frame.generalPurpose[2];
                const uint64_t token = frame.generalPurpose[3];
                if (size != 0 && count > std::numeric_limits<size_t>::max() / size) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const size_t bytes = static_cast<size_t>(size * count);
                if (bytes != 0) {
                    auto* destination = writableGuestBytes(frame, buffer, bytes);
                    if (destination == nullptr) {
                        frame.generalPurpose[0] = 0;
                        return core::Status::ok();
                    }
                    const size_t read = std::fread(destination, static_cast<size_t>(size),
                                                   static_cast<size_t>(count),
                                                   hostStream(token));
                    frame.generalPurpose[0] = read;
                } else {
                    frame.generalPurpose[0] = count;
                }
                return core::Status::ok();
            }
            if (symbol == "fseek") {
                const uint64_t token = frame.generalPurpose[0];
                if (standardStream(token)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const int result = _fseeki64(
                    hostStream(token), static_cast<__int64>(frame.generalPurpose[1]),
                    static_cast<int>(frame.generalPurpose[2]));
                if (result != 0) setDarwinErrno(state, 22);  // EINVAL
                frame.generalPurpose[0] = result == 0 ? 0 : ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol == "ftell") {
                const uint64_t token = frame.generalPurpose[0];
                const __int64 position = standardStream(token)
                    ? 0 : _ftelli64(hostStream(token));
                frame.generalPurpose[0] = position < 0
                    ? ~uint64_t{0} : static_cast<uint64_t>(position);
                return core::Status::ok();
            }
            if (symbol == "rewind") {
                const uint64_t token = frame.generalPurpose[0];
                if (!standardStream(token)) std::rewind(hostStream(token));
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "flockfile" || symbol == "funlockfile") {
                const uint64_t token = frame.generalPurpose[0];
                if (!standardStream(token)) {
                    if (symbol == "flockfile") _lock_file(hostStream(token));
                    else _unlock_file(hostStream(token));
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "putc") {
                const int value = static_cast<int>(frame.generalPurpose[0]);
                const int written =
                    std::fputc(value, hostStream(frame.generalPurpose[1]));
                if (frame.generalPurpose[1] == kStderrToken) std::fflush(stderr);
                frame.generalPurpose[0] = written == EOF
                    ? ~uint64_t{0} : static_cast<uint64_t>(written);
                return core::Status::ok();
            }
            if (symbol == "getline") {
                auto* lineSlot = writableGuestBytes(frame, frame.generalPurpose[0],
                                                    sizeof(uint64_t));
                auto* capacitySlot = writableGuestBytes(
                    frame, frame.generalPurpose[1], sizeof(uint64_t));
                if (lineSlot == nullptr || capacitySlot == nullptr) {
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                uint64_t line = 0;
                uint64_t capacity = 0;
                std::memcpy(&line, lineSlot, sizeof(line));
                std::memcpy(&capacity, capacitySlot, sizeof(capacity));
                FILE* stream = hostStream(frame.generalPurpose[2]);
                std::string collected;
                char chunk[4096];
                while (std::fgets(chunk, sizeof(chunk), stream) != nullptr) {
                    collected.append(chunk);
                    if (!collected.empty() && collected.back() == '\n') break;
                }
                if (collected.empty()) {
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                const size_t needed = collected.size() + 1;
                if (line == 0 || capacity < needed) {
                    uint64_t replacement = line == 0
                        ? state->primitives.allocateGuestMemory(needed)
                        : state->primitives.reallocateGuestMemory(line, needed);
                    if (replacement == 0) {
                        frame.generalPurpose[0] = ~uint64_t{0};
                        return core::Status::ok();
                    }
                    line = replacement;
                    capacity = needed;
                    std::memcpy(lineSlot, &line, sizeof(line));
                    std::memcpy(capacitySlot, &capacity, sizeof(capacity));
                }
                auto* destination = writableGuestBytes(frame, line, needed);
                if (destination == nullptr) {
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                std::memcpy(destination, collected.c_str(), needed);
                frame.generalPurpose[0] =
                    static_cast<uint64_t>(collected.size());
                return core::Status::ok();
            }
            return core::Status::ok();
        }, guestAddress);
}

core::Status bindPThreadTls(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t& guestAddress) {
    const std::string symbol(identity);
    return bindWin32ProviderCall("libSystem", identity, bridge,
        [state, symbol](auto& frame) {
            const uint64_t threadToken = state->primitives.currentThreadToken();
            std::lock_guard lock(state->mutex);
            if (symbol == "pthread_key_init_np") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            const uint64_t key = frame.generalPurpose[0];
            if (symbol == "pthread_getspecific") {
                const auto thread = state->pthreadSpecifics.find(threadToken);
                if (thread == state->pthreadSpecifics.end()) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const auto value = thread->second.find(key);
                frame.generalPurpose[0] =
                    value == thread->second.end() ? 0 : value->second;
                return core::Status::ok();
            }
            state->pthreadSpecifics[threadToken][key] = frame.generalPurpose[1];
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }, guestAddress);
}

// ---- POSIX file, directory and process surface ----------------------------
//
// Guest file descriptors are host CRT descriptors: `write`, `close` and the
// stdio facade already share that convention, so a descriptor returned by
// `open` is passed verbatim to `_read`, `_lseeki64` and `_close`. Paths pass
// through verbatim as well, exactly like `fopen`: Mosaic does not translate the
// Darwin filesystem namespace for translated guests yet.

constexpr int kDarwinEPERM = 1;
constexpr int kDarwinENOENT = 2;
constexpr int kDarwinEBADF = 9;
constexpr int kDarwinENOMEM = 12;
constexpr int kDarwinEACCES = 13;
constexpr int kDarwinEEXIST = 17;
constexpr int kDarwinENOTDIR = 20;
constexpr int kDarwinEISDIR = 21;
constexpr int kDarwinEINVAL = 22;
constexpr int kDarwinEMFILE = 24;
constexpr int kDarwinENOSPC = 28;
constexpr int kDarwinETIMEDOUT = 60;
constexpr int kDarwinELOOP = 62;
constexpr int kDarwinENOSYS = 78;

constexpr uint16_t kDarwinSIFIFO = 0x1000;
constexpr uint16_t kDarwinSIFCHR = 0x2000;
constexpr uint16_t kDarwinSIFDIR = 0x4000;
constexpr uint16_t kDarwinSIFREG = 0x8000;
constexpr uint16_t kDarwinSIFLNK = 0xA000;

// Darwin arm64 `struct stat` is 144 bytes; `struct dirent` is 1048 bytes with
// `d_name` at offset 21.
constexpr size_t kDarwinStatSize = 144;
constexpr size_t kDarwinDirentSize = 1048;
constexpr size_t kDarwinDirentNameOffset = 21;
constexpr uint16_t kDarwinDirentRecordLength = 1048;
constexpr size_t kDarwinDirentNameCapacity = kDarwinDirentSize -
                                             kDarwinDirentNameOffset - 1;

constexpr int kDarwinOAccMode = 0x3;
constexpr int kDarwinOWriteOnly = 0x1;
constexpr int kDarwinOReadWrite = 0x2;
constexpr int kDarwinOAppend = 0x8;
constexpr int kDarwinONoFollow = 0x100;
constexpr int kDarwinOCreate = 0x200;
constexpr int kDarwinOTruncate = 0x400;
constexpr int kDarwinOExclusive = 0x800;
constexpr int kDarwinODirectory = 0x100000;
constexpr int kDarwinOCloExec = 0x1000000;

constexpr uint32_t kDarwinInteractiveUid = 501;
// macOS gives the first interactive user the "staff" group.
constexpr uint32_t kDarwinInteractiveGid = 20;

int darwinErrnoFromHost(int hostValue) noexcept {
    // The CRT and Darwin agree on the ANSI C values that this layer produces;
    // keep the mapping explicit so a host-specific value cannot leak through.
    switch (hostValue) {
        case EPERM: return kDarwinEPERM;
        case ENOENT: return kDarwinENOENT;
        case EBADF: return kDarwinEBADF;
        case ENOMEM: return kDarwinENOMEM;
        case EACCES: return kDarwinEACCES;
        case EEXIST: return kDarwinEEXIST;
        case ENOTDIR: return kDarwinENOTDIR;
        case EISDIR: return kDarwinEISDIR;
        case EINVAL: return kDarwinEINVAL;
        case EMFILE: return kDarwinEMFILE;
        case ENOSPC: return kDarwinENOSPC;
        case ETIMEDOUT: return kDarwinETIMEDOUT;
        case ELOOP: return kDarwinELOOP;
        default: return hostValue;
    }
}

bool hostPathIsDirectory(const std::string& path) noexcept {
    const DWORD attributes = GetFileAttributesA(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES &&
           (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool hostPathIsReparsePoint(const std::string& path) noexcept {
    // GetFileAttributes reports the attributes of the link itself, so this is
    // the "lstat" view of the entry.
    const DWORD attributes = GetFileAttributesA(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES &&
           (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

uint16_t darwinModeFromHost(uint16_t hostMode, bool symbolicLink) noexcept {
    uint16_t mode = kDarwinSIFREG;
    if (symbolicLink) {
        mode = kDarwinSIFLNK;
    } else if ((hostMode & _S_IFMT) == _S_IFDIR) {
        mode = kDarwinSIFDIR;
    } else if ((hostMode & _S_IFMT) == _S_IFCHR) {
        mode = kDarwinSIFCHR;
    } else if ((hostMode & _S_IFMT) == _S_IFIFO) {
        mode = kDarwinSIFIFO;
    }
    const uint16_t type = mode;
    mode |= 0444;
    if ((hostMode & _S_IWRITE) != 0) mode |= 0200;
    // Directories (and symbolic links, which Darwin reports as 0777) need
    // their execute bits; test the saved type, not the perms-merged value.
    if (type == kDarwinSIFDIR || type == kDarwinSIFLNK) mode |= 0111;
    return mode;
}

// MSVC rejects an elaborated `struct __stat64` declaration inside a generic
// lambda body (C3878); naming the CRT struct through a file-scope alias keeps
// the provider bindings free of that parser workaround at every use site. The
// alias is written with an explicit global qualifier because an unqualified
// elaborated specifier inside `mosaic::runtime::detail` would declare a new,
// incomplete nested `_stat64` tag instead of referring to the CRT's.
using Win32HostStat = struct ::_stat64;

void storeDarwinStat(uint8_t* out, const Win32HostStat& host,
                     bool symbolicLink) noexcept {
    std::memset(out, 0, kDarwinStatSize);
    const auto put32 = [out](size_t offset, uint32_t value) {
        std::memcpy(out + offset, &value, sizeof(value));
    };
    const auto put16 = [out](size_t offset, uint16_t value) {
        std::memcpy(out + offset, &value, sizeof(value));
    };
    const auto put64 = [out](size_t offset, uint64_t value) {
        std::memcpy(out + offset, &value, sizeof(value));
    };
    const uint16_t mode = darwinModeFromHost(host.st_mode, symbolicLink);
    put32(0, static_cast<uint32_t>(host.st_dev));
    put16(4, mode);
    put16(6, mode == kDarwinSIFDIR ? 2 : 1);
    put64(8, static_cast<uint64_t>(host.st_ino));
    put32(16, kDarwinInteractiveUid);
    put32(20, kDarwinInteractiveGid);
    put32(24, static_cast<uint32_t>(host.st_dev));
    const auto putTimespec = [&](size_t offset, int64_t seconds) {
        put64(offset, static_cast<uint64_t>(seconds));
        put64(offset + 8, 0);
    };
    putTimespec(32, static_cast<int64_t>(host.st_atime));
    putTimespec(48, static_cast<int64_t>(host.st_mtime));
    putTimespec(64, static_cast<int64_t>(host.st_ctime));
    // Windows creation time is only reachable through the Win32 attribute
    // APIs; zero is Darwin's "unknown" value instead of a fabricated time.
    putTimespec(80, 0);
    const uint64_t size = symbolicLink ? 0 : static_cast<uint64_t>(host.st_size);
    put64(96, size);
    put64(104, (size + 511U) / 512U);
    put32(112, 4096);
}

uint8_t darwinDirentType(std::filesystem::file_type type) noexcept {
    switch (type) {
        case std::filesystem::file_type::fifo: return 1;       // DT_FIFO
        case std::filesystem::file_type::character: return 2;  // DT_CHR
        case std::filesystem::file_type::directory: return 4;  // DT_DIR
        case std::filesystem::file_type::block: return 6;      // DT_BLK
        case std::filesystem::file_type::regular: return 8;    // DT_REG
        case std::filesystem::file_type::symlink: return 10;   // DT_LNK
        case std::filesystem::file_type::socket: return 12;    // DT_SOCK
        default: return 0;                                     // DT_UNKNOWN
    }
}

/// Enumerates one directory for `opendir`. Returns 0 or a Darwin errno.
int buildDirectoryEntries(const std::string& path,
                          std::vector<Win32DirEntry>& entries) {
    entries.clear();
    entries.push_back({".", 4});
    entries.push_back({"..", 4});
    std::error_code error;
    std::filesystem::directory_iterator iterator(path, error);
    if (error) {
        return error == std::errc::no_such_file_or_directory
            ? kDarwinENOENT : darwinErrnoFromHost(error.value());
    }
    const std::filesystem::directory_iterator end;
    while (iterator != end) {
        std::error_code statusError;
        const auto status = iterator->symlink_status(statusError);
        const auto name = iterator->path().filename().u8string();
        entries.push_back({
            std::string(name.begin(), name.end()),
            statusError ? uint8_t{0} : darwinDirentType(status.type())});
        iterator.increment(error);
        if (error) return darwinErrnoFromHost(error.value());
    }
    // Darwin leaves readdir order unspecified; sorting keeps guest output and
    // tests deterministic.
    std::sort(entries.begin() + 2, entries.end(),
              [](const Win32DirEntry& left, const Win32DirEntry& right) {
                  return left.name < right.name;
              });
    return 0;
}

const char* darwinErrorText(int value) noexcept {
    switch (value) {
        case kDarwinEPERM: return "Operation not permitted";
        case kDarwinENOENT: return "No such file or directory";
        case 5: return "Input/output error";
        case kDarwinEBADF: return "Bad file descriptor";
        case kDarwinENOMEM: return "Cannot allocate memory";
        case kDarwinEACCES: return "Permission denied";
        case kDarwinEEXIST: return "File exists";
        case kDarwinENOTDIR: return "Not a directory";
        case kDarwinEISDIR: return "Is a directory";
        case kDarwinEINVAL: return "Invalid argument";
        case kDarwinEMFILE: return "Too many open files";
        case kDarwinENOSPC: return "No space left on device";
        case kDarwinETIMEDOUT: return "Operation timed out";
        case kDarwinELOOP: return "Too many levels of symbolic links";
        case kDarwinENOSYS: return "Function not implemented";
        default: return nullptr;
    }
}

core::Status invalidGuestMemory(std::string_view operation) {
    return core::Status::error(
        core::StatusCode::InvalidFormat,
        std::string(operation) + " touches unmapped guest memory");
}

core::Status bindPosixFileSurface(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(identity));
    return bindWin32ProviderCall("libSystem", identity, bridge,
        [state, symbol](auto& frame) -> core::Status {
            if (symbol == "open") {
                std::string path;
                auto status = readGuestCString(frame, frame.generalPurpose[0], path,
                                               "open path");
                if (!status) return status;
                const int flags = static_cast<int>(frame.generalPurpose[1]);
                const int mode = static_cast<int>(frame.generalPurpose[2]);
                int hostFlags = _O_BINARY;
                switch (flags & kDarwinOAccMode) {
                    case 0: hostFlags |= _O_RDONLY; break;
                    case kDarwinOWriteOnly: hostFlags |= _O_WRONLY; break;
                    case kDarwinOReadWrite: hostFlags |= _O_RDWR; break;
                    default:
                        setDarwinErrno(state, kDarwinEINVAL);
                        frame.generalPurpose[0] = ~uint64_t{0};
                        return core::Status::ok();
                }
                if ((flags & kDarwinOAppend) != 0) hostFlags |= _O_APPEND;
                if ((flags & kDarwinOCreate) != 0) hostFlags |= _O_CREAT;
                if ((flags & kDarwinOTruncate) != 0) hostFlags |= _O_TRUNC;
                if ((flags & kDarwinOExclusive) != 0) hostFlags |= _O_EXCL;
                if ((flags & kDarwinOCloExec) != 0) hostFlags |= _O_NOINHERIT;
                if ((flags & kDarwinONoFollow) != 0 &&
                    hostPathIsReparsePoint(path)) {
                    setDarwinErrno(state, kDarwinELOOP);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                if ((flags & kDarwinODirectory) != 0 &&
                    !hostPathIsDirectory(path)) {
                    setDarwinErrno(state, hostPathIsReparsePoint(path) ||
                            GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES
                        ? kDarwinENOTDIR : kDarwinENOENT);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                const int hostMode = _S_IREAD |
                    (((mode & 0200) != 0 || (flags & kDarwinOCreate) == 0)
                         ? _S_IWRITE : 0);
                errno = 0;
                const int descriptor = _open(path.c_str(), hostFlags, hostMode);
                if (descriptor < 0) {
                    setDarwinErrno(state, darwinErrnoFromHost(errno));
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                frame.generalPurpose[0] = static_cast<uint64_t>(descriptor);
                return core::Status::ok();
            }
            if (symbol == "read") {
                const int descriptor = static_cast<int>(frame.generalPurpose[0]);
                size_t count = static_cast<size_t>(frame.generalPurpose[2]);
                count = (std::min)(count, static_cast<size_t>(INT_MAX));
                if (count == 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                auto* destination = writableGuestBytes(
                    frame, frame.generalPurpose[1], count);
                if (destination == nullptr) return invalidGuestMemory("read");
                errno = 0;
                const int result = _read(descriptor, destination,
                                         static_cast<unsigned int>(count));
                if (result < 0) {
                    setDarwinErrno(state, darwinErrnoFromHost(errno));
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                frame.generalPurpose[0] = static_cast<uint64_t>(result);
                return core::Status::ok();
            }
            if (symbol == "lseek") {
                const int descriptor = static_cast<int>(frame.generalPurpose[0]);
                const auto offset = static_cast<int64_t>(frame.generalPurpose[1]);
                const int whence = static_cast<int>(frame.generalPurpose[2]);
                if (whence < 0 || whence > 2) {
                    setDarwinErrno(state, kDarwinEINVAL);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                errno = 0;
                const __int64 result = _lseeki64(descriptor, offset, whence);
                if (result < 0) {
                    setDarwinErrno(state, darwinErrnoFromHost(errno));
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                frame.generalPurpose[0] = static_cast<uint64_t>(result);
                return core::Status::ok();
            }
            if (symbol == "fstat") {
                Win32HostStat host {};
                errno = 0;
                if (_fstat64(static_cast<int>(frame.generalPurpose[0]), &host) != 0) {
                    setDarwinErrno(state, darwinErrnoFromHost(errno));
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                auto* out = writableGuestBytes(
                    frame, frame.generalPurpose[1], kDarwinStatSize);
                if (out == nullptr) return invalidGuestMemory("fstat");
                storeDarwinStat(out, host, false);
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            // stat / lstat
            std::string path;
            auto status = readGuestCString(frame, frame.generalPurpose[0], path,
                                           "stat path");
            if (!status) return status;
            Win32HostStat host {};
            errno = 0;
            if (_stat64(path.c_str(), &host) != 0) {
                setDarwinErrno(state, darwinErrnoFromHost(errno));
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            const bool symbolicLink =
                symbol == "lstat" && hostPathIsReparsePoint(path);
            auto* out = writableGuestBytes(
                frame, frame.generalPurpose[1], kDarwinStatSize);
            if (out == nullptr) return invalidGuestMemory(symbol);
            storeDarwinStat(out, host, symbolicLink);
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }, guestAddress);
}

core::Status bindPosixDirectorySurface(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(identity));
    return bindWin32ProviderCall("libSystem", identity, bridge,
        [state, symbol](auto& frame) -> core::Status {
            if (symbol == "opendir") {
                std::string path;
                auto status = readGuestCString(frame, frame.generalPurpose[0],
                                               path, "opendir path");
                if (!status) return status;
                if (!hostPathIsDirectory(path)) {
                    const DWORD attributes = GetFileAttributesA(path.c_str());
                    setDarwinErrno(state,
                                   attributes == INVALID_FILE_ATTRIBUTES
                                       ? kDarwinENOENT : kDarwinENOTDIR);
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                std::vector<Win32DirEntry> entries;
                const int failure = buildDirectoryEntries(path, entries);
                if (failure != 0) {
                    setDarwinErrno(state, failure);
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                auto stream = std::make_shared<Win32DirectoryStream>();
                stream->entries = std::move(entries);
                std::lock_guard lock(state->mutex);
                const uint64_t token = state->nextDirectoryToken++;
                state->directories.emplace(token, std::move(stream));
                frame.generalPurpose[0] = token;
                return core::Status::ok();
            }
            if (symbol == "readdir") {
                std::shared_ptr<Win32DirectoryStream> stream;
                {
                    std::lock_guard lock(state->mutex);
                    const auto found = state->directories.find(
                        frame.generalPurpose[0]);
                    if (found != state->directories.end()) stream = found->second;
                }
                if (stream == nullptr) {
                    setDarwinErrno(state, kDarwinEBADF);
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                if (stream->next >= stream->entries.size()) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const auto& entry = stream->entries[stream->next++];
                if (stream->guestBuffer == 0) {
                    stream->guestBuffer =
                        state->primitives.allocateGuestMemory(kDarwinDirentSize);
                    if (stream->guestBuffer == 0) {
                        setDarwinErrno(state, kDarwinENOMEM);
                        frame.generalPurpose[0] = 0;
                        return core::Status::ok();
                    }
                }
                auto* out = writableGuestBytes(
                    frame, stream->guestBuffer, kDarwinDirentSize);
                if (out == nullptr) return invalidGuestMemory("readdir");
                std::memset(out, 0, kDarwinDirentSize);
                const uint64_t seekOffset = static_cast<uint64_t>(stream->next);
                std::memcpy(out + 8, &seekOffset, sizeof(seekOffset));
                const uint16_t recordLength = kDarwinDirentRecordLength;
                std::memcpy(out + 16, &recordLength, sizeof(recordLength));
                const uint16_t nameLength = static_cast<uint16_t>(
                    (std::min)(entry.name.size(), kDarwinDirentNameCapacity));
                std::memcpy(out + 18, &nameLength, sizeof(nameLength));
                out[20] = entry.type;
                std::memcpy(out + kDarwinDirentNameOffset, entry.name.data(),
                            nameLength);
                frame.generalPurpose[0] = stream->guestBuffer;
                return core::Status::ok();
            }
            // closedir
            uint64_t buffer = 0;
            {
                std::lock_guard lock(state->mutex);
                const auto found = state->directories.find(frame.generalPurpose[0]);
                if (found == state->directories.end()) {
                    setDarwinErrno(state, kDarwinEBADF);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                buffer = found->second->guestBuffer;
                state->directories.erase(found);
            }
            if (buffer != 0) state->primitives.releaseGuestMemory(buffer);
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }, guestAddress);
}

core::Status bindPosixProcessSurface(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(identity));
    return bindWin32ProviderCall("libSystem", identity, bridge,
        [state, symbol](auto& frame) -> core::Status {
            if (symbol == "getgid") {
                frame.generalPurpose[0] = kDarwinInteractiveGid;
                return core::Status::ok();
            }
            if (symbol == "seteuid" || symbol == "setegid") {
                // Mosaic models one interactive identity. Changing to that
                // identity is a no-op success; any other identity change would
                // be a privilege operation the host cannot honour.
                const uint64_t current = symbol == "seteuid"
                    ? kDarwinInteractiveUid : kDarwinInteractiveGid;
                if (frame.generalPurpose[0] == current) {
                    frame.generalPurpose[0] = 0;
                } else {
                    setDarwinErrno(state, kDarwinEPERM);
                    frame.generalPurpose[0] = ~uint64_t{0};
                }
                return core::Status::ok();
            }
            if (symbol == "fork" || symbol == "execl") {
                // A translated guest cannot fork its address space or replace
                // itself with a Darwin image. ENOSYS is Darwin's own answer for
                // an unavailable system service and lets callers fall back.
                setDarwinErrno(state, kDarwinENOSYS);
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol == "dup2") {
                // The CRT returns 0 on success; Darwin returns the new
                // descriptor, which callers use directly.
                const int target = static_cast<int>(frame.generalPurpose[1]);
                errno = 0;
                if (_dup2(static_cast<int>(frame.generalPurpose[0]), target) != 0) {
                    setDarwinErrno(state, darwinErrnoFromHost(errno));
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                frame.generalPurpose[0] = static_cast<uint64_t>(target);
                return core::Status::ok();
            }
            if (symbol == "pipe") {
                auto* out = writableGuestBytes(frame, frame.generalPurpose[0],
                                               2 * sizeof(int32_t));
                if (out == nullptr) return invalidGuestMemory("pipe");
                int descriptors[2] = {-1, -1};
                errno = 0;
                if (_pipe(descriptors, 4096, _O_BINARY) != 0) {
                    setDarwinErrno(state, darwinErrnoFromHost(errno));
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                std::memcpy(out, descriptors, sizeof(descriptors));
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "strerror") {
                const int value = static_cast<int>(frame.generalPurpose[0]);
                if (state->errorMessageSlot == 0) {
                    state->errorMessageSlot =
                        state->primitives.allocateGuestMemory(256);
                    if (state->errorMessageSlot == 0) {
                        frame.generalPurpose[0] = 0;
                        return core::Status::ok();
                    }
                }
                auto* out = writableGuestBytes(frame, state->errorMessageSlot, 256);
                if (out == nullptr) return invalidGuestMemory("strerror");
                std::string text;
                if (const char* known = darwinErrorText(value); known != nullptr) {
                    text = known;
                } else {
                    text = "Unknown error: " + std::to_string(value);
                }
                std::memset(out, 0, 256);
                std::memcpy(out, text.data(), (std::min)(text.size(), size_t{255}));
                frame.generalPurpose[0] = state->errorMessageSlot;
                return core::Status::ok();
            }
            // asl_vlog: deprecated ASL. Client and message objects are not
            // modelled, and the call has no failure channel, so it is a no-op.
            static std::atomic<bool> reportedOnce{false};
            if (!reportedOnce.exchange(true)) {
                core::logMessage(
                    core::LogLevel::Debug, "asl",
                    "guest used the deprecated ASL logging API; messages are not forwarded");
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }, guestAddress);
}

namespace {
constexpr int kDarwinEIO = 5;
constexpr int kDarwinECHILD = 10;
constexpr int kDarwinEFAULT = 14;
constexpr int kDarwinENOTTY = 25;
constexpr int kDarwinERANGE = 34;
constexpr int kDarwinENOTSUP = 45;
constexpr int kDarwinENAMETOOLONG = 63;
constexpr int kDarwinEILSEQ = 92;
constexpr int kDarwinENOATTR = 93;

core::Status writeGuestValue(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t address,
    const void* value, size_t size, std::string_view label) {
    if (address == 0) return core::Status::ok();
    auto* out = writableGuestBytes(frame, address, size);
    if (out == nullptr) {
        return core::Status::error(
            core::StatusCode::InvalidFormat,
            std::string(label) + " is outside writable guest memory");
    }
    std::memcpy(out, value, size);
    return core::Status::ok();
}

std::string darwinSlashes(std::string path) {
    for (char& ch : path) {
        if (ch == '\\') ch = '/';
    }
    return path;
}

bool lookupGuestEnvironment(
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    std::string_view name, std::string& value) {
    if (!state) return false;
    bool found = false;
    const auto status = state->environment.lookup(name, value, found);
    return static_cast<bool>(status) && found;
}

std::string guestHomeDirectory(
    const std::shared_ptr<Win32LibSystemProviderState>& state) {
    std::string value;
    for (const char* name : {"CFFIXED_USER_HOME", "HOME", "USERPROFILE"}) {
        if (lookupGuestEnvironment(state, name, value) && !value.empty()) {
            return darwinSlashes(value);
        }
    }
    if (const char* host = std::getenv("USERPROFILE");
        host != nullptr && host[0] != '\0') {
        return darwinSlashes(host);
    }
    return "C:/Users/mobile";
}

void writeLittle32(uint8_t* out, size_t offset, uint32_t value) noexcept {
    std::memcpy(out + offset, &value, sizeof(value));
}
void writeLittle64(uint8_t* out, size_t offset, uint64_t value) noexcept {
    std::memcpy(out + offset, &value, sizeof(value));
}

uint64_t monotonicNanoseconds() noexcept {
    static const uint64_t frequency = [] {
        LARGE_INTEGER value{};
        QueryPerformanceFrequency(&value);
        return value.QuadPart > 0 ? static_cast<uint64_t>(value.QuadPart) : 1ULL;
    }();
    LARGE_INTEGER counter{};
    QueryPerformanceCounter(&counter);
    const uint64_t ticks = static_cast<uint64_t>(counter.QuadPart);
    return static_cast<uint64_t>((ticks / frequency) * 1000000000ULL +
                                 ((ticks % frequency) * 1000000000ULL) / frequency);
}

uint64_t physicalMemoryBytes() noexcept {
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    if (!GlobalMemoryStatusEx(&status)) return 0;
    return static_cast<uint64_t>(status.ullTotalPhys);
}
}  // namespace

core::Status bindDarwinLibcExtras(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(identity));
    return bindWin32ProviderCall("libSystem", identity, bridge,
        [state, symbol](auto& frame) -> core::Status {
            if (symbol == "atoi" || symbol == "atol" || symbol == "strtoul") {
                std::string text;
                auto status = readGuestCString(frame, frame.generalPurpose[0], text,
                                               "strtol input");
                if (!status) return status;
                errno = 0;
                int base = 10;
                uint64_t endAddress = 0;
                const bool endPointer = symbol == "strtoul" && frame.generalPurpose[1] != 0;
                const char* begin = text.c_str();
                char* end = nullptr;
                const unsigned long long value =
                    std::strtoull(begin, &end, base);
                if (endPointer) {
                    const size_t consumed = static_cast<size_t>(end - begin);
                    endAddress = frame.generalPurpose[0] + consumed;
                }
                if (errno == ERANGE) setDarwinErrno(state, kDarwinERANGE);
                if (symbol == "strtoul") {
                    frame.generalPurpose[0] = value;
                    if (endPointer) {
                        auto endStatus = writeGuestValue(
                            frame, frame.generalPurpose[1], &endAddress,
                            sizeof(endAddress), "strtoul endptr");
                        if (!endStatus) return endStatus;
                    }
                    return core::Status::ok();
                }
                frame.generalPurpose[0] =
                    static_cast<uint64_t>(static_cast<int64_t>(
                        static_cast<long long>(value)));
                return core::Status::ok();
            }
            if (symbol == "strtod" || symbol == "strtod_l" ||
                symbol == "strtof_l") {
                std::string text;
                auto status = readGuestCString(frame, frame.generalPurpose[0], text,
                                               "strtod input");
                if (!status) return status;
                errno = 0;
                const char* begin = text.c_str();
                char* end = nullptr;
                const double value = std::strtod(begin, &end);
                if (errno == ERANGE) setDarwinErrno(state, kDarwinERANGE);
                const uint64_t endptr = frame.generalPurpose[1];
                if (endptr != 0) {
                    uint64_t endAddress = frame.generalPurpose[0] +
                        static_cast<uint64_t>(end - begin);
                    auto endStatus = writeGuestValue(
                        frame, endptr, &endAddress, sizeof(endAddress),
                        "strtod endptr");
                    if (!endStatus) return endStatus;
                }
                if (symbol == "strtof_l") {
                    const float narrowed = static_cast<float>(value);
                    uint64_t low = 0;
                    std::memcpy(&low, &narrowed, sizeof(narrowed));
                    frame.vectors[0][0] = low;
                    frame.vectors[0][1] = 0;
                } else {
                    std::memcpy(&frame.vectors[0][0], &value, sizeof(value));
                    frame.vectors[0][1] = 0;
                }
                return core::Status::ok();
            }
            if (symbol == "strncasecmp_l") {
                std::string left;
                std::string right;
                auto status = readGuestCString(frame, frame.generalPurpose[0], left,
                                               "strncasecmp left");
                if (!status) return status;
                status = readGuestCString(frame, frame.generalPurpose[1], right,
                                          "strncasecmp right");
                if (!status) return status;
                const size_t count = static_cast<size_t>(frame.generalPurpose[2]);
                const size_t limit = (std::min)({left.size(), right.size(), count});
                int result = 0;
                for (size_t index = 0; index < limit; ++index) {
                    const unsigned char a = static_cast<unsigned char>(
                        std::tolower(static_cast<unsigned char>(left[index])));
                    const unsigned char b = static_cast<unsigned char>(
                        std::tolower(static_cast<unsigned char>(right[index])));
                    if (a != b) { result = static_cast<int>(a) - static_cast<int>(b); break; }
                }
                if (result == 0 && limit < count) {
                    if (left.size() == limit && right.size() > limit) {
                        result = -static_cast<int>(static_cast<unsigned char>(right[limit]));
                    } else if (right.size() == limit && left.size() > limit) {
                        result = static_cast<int>(static_cast<unsigned char>(left[limit]));
                    }
                }
                frame.generalPurpose[0] = static_cast<uint64_t>(
                    static_cast<int64_t>(result));
                return core::Status::ok();
            }
            if (symbol == "qsort") {
                const uint64_t base = frame.generalPurpose[0];
                const size_t count = static_cast<size_t>(frame.generalPurpose[1]);
                const size_t elementSize = static_cast<size_t>(frame.generalPurpose[2]);
                const uint64_t comparator = frame.generalPurpose[3];
                if (base == 0 || count < 2 || elementSize == 0 || comparator == 0)
                    return core::Status::ok();
                if (count > std::numeric_limits<size_t>::max() / elementSize) {
                    return core::Status::error(core::StatusCode::InvalidArgument,
                                               "qsort element count overflows");
                }
                const size_t total = count * elementSize;
                auto* data = writableGuestBytes(frame, base, total);
                if (data == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "qsort array is not writable guest memory");
                }
                std::vector<uint8_t> scratch(elementSize);
                auto compare = [&](size_t left, size_t right, int& result) -> core::Status {
                    std::array<uint64_t, 8> arguments{};
                    arguments[0] = base + static_cast<uint64_t>(left * elementSize);
                    arguments[1] = base + static_cast<uint64_t>(right * elementSize);
                    uint64_t raw = 0;
                    auto status = invokeWin32GuestFunctionArgs(
                        state, comparator, arguments, 2, raw);
                    if (!status) return status;
                    result = static_cast<int32_t>(raw);
                    return core::Status::ok();
                };
                auto swapElements = [&](size_t left, size_t right) {
                    if (left == right) return;
                    std::memcpy(scratch.data(), data + left * elementSize, elementSize);
                    std::memcpy(data + left * elementSize, data + right * elementSize,
                                elementSize);
                    std::memcpy(data + right * elementSize, scratch.data(), elementSize);
                };
                // In-place heapsort: no recursion and O(n log n) guest comparator calls.
                auto siftDown = [&](size_t root, size_t end, bool& failed,
                                    core::Status& failure) {
                    while (true) {
                        size_t child = root * 2 + 1;
                        if (child >= end) break;
                        if (child + 1 < end) {
                            int order = 0;
                            failure = compare(child, child + 1, order);
                            if (!failure) { failed = true; return; }
                            if (order < 0) ++child;
                        }
                        int order = 0;
                        failure = compare(root, child, order);
                        if (!failure) { failed = true; return; }
                        if (order >= 0) break;
                        swapElements(root, child);
                        root = child;
                    }
                };
                bool failed = false;
                core::Status failure = core::Status::ok();
                for (size_t start = count / 2; start > 0; --start) {
                    siftDown(start - 1, count, failed, failure);
                    if (failed) return failure;
                }
                for (size_t end = count; end > 1; --end) {
                    swapElements(0, end - 1);
                    siftDown(0, end - 1, failed, failure);
                    if (failed) return failure;
                }
                return core::Status::ok();
            }
            if (symbol == "bsearch") {
                const uint64_t key = frame.generalPurpose[0];
                const uint64_t base = frame.generalPurpose[1];
                const size_t count = static_cast<size_t>(frame.generalPurpose[2]);
                const size_t elementSize = static_cast<size_t>(frame.generalPurpose[3]);
                const uint64_t comparator = frame.generalPurpose[4];
                if (base == 0 || count == 0 || elementSize == 0 || comparator == 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                if (count > std::numeric_limits<size_t>::max() / elementSize) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                if (readableGuestBytes(frame, base, count * elementSize) == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "bsearch array is outside readable guest memory");
                }
                size_t low = 0;
                size_t high = count;
                while (low < high) {
                    const size_t mid = low + (high - low) / 2;
                    std::array<uint64_t, 8> arguments{};
                    arguments[0] = key;
                    arguments[1] = base + static_cast<uint64_t>(mid * elementSize);
                    uint64_t raw = 0;
                    auto status = invokeWin32GuestFunctionArgs(
                        state, comparator, arguments, 2, raw);
                    if (!status) return status;
                    const int order = static_cast<int32_t>(raw);
                    if (order == 0) {
                        frame.generalPurpose[0] = arguments[1];
                        return core::Status::ok();
                    }
                    if (order < 0) high = mid;
                    else low = mid + 1;
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "memset_pattern16") {
                const uint64_t destination = frame.generalPurpose[0];
                const uint64_t pattern = frame.generalPurpose[1];
                const size_t count = static_cast<size_t>(frame.generalPurpose[2]);
                if (count == 0) return core::Status::ok();
                const auto* patternBytes = readableGuestBytes(frame, pattern, 16);
                if (patternBytes == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "memset_pattern16 pattern is unreadable");
                }
                uint8_t patternCopy[16];
                std::memcpy(patternCopy, patternBytes, sizeof(patternCopy));
                auto* out = writableGuestBytes(frame, destination, count);
                if (out == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "memset_pattern16 destination is not writable");
                }
                for (size_t offset = 0; offset < count; offset += 16) {
                    const size_t chunk = (std::min)(size_t{16}, count - offset);
                    std::memcpy(out + offset, patternCopy, chunk);
                }
                return core::Status::ok();
            }
            if (symbol == "malloc_type_malloc") {
                const size_t size = static_cast<size_t>(frame.generalPurpose[0]);
                frame.generalPurpose[0] = state->primitives.allocateGuestMemory(size == 0 ? 1 : size);
                return core::Status::ok();
            }
            if (symbol == "malloc_type_calloc") {
                const size_t count = static_cast<size_t>(frame.generalPurpose[0]);
                const size_t size = static_cast<size_t>(frame.generalPurpose[1]);
                if (size != 0 && count > std::numeric_limits<size_t>::max() / size) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const size_t bytes = count * size;
                const uint64_t address =
                    state->primitives.allocateGuestMemory(bytes == 0 ? 1 : bytes);
                if (address != 0 && bytes != 0) {
                    std::memset(reinterpret_cast<void*>(address), 0, bytes);
                }
                frame.generalPurpose[0] = address;
                return core::Status::ok();
            }
            if (symbol == "malloc_type_realloc") {
                const uint64_t address = frame.generalPurpose[0];
                const size_t size = static_cast<size_t>(frame.generalPurpose[1]);
                if (address == 0) {
                    frame.generalPurpose[0] =
                        state->primitives.allocateGuestMemory(size == 0 ? 1 : size);
                } else {
                    frame.generalPurpose[0] =
                        state->primitives.reallocateGuestMemory(address, size);
                }
                return core::Status::ok();
            }
            if (symbol == "wcslen") {
                const uint64_t address = frame.generalPurpose[0];
                if (address == 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                size_t length = 0;
                while (length < (1U << 20)) {
                    const auto* unit = readableGuestBytes(
                        frame, address + length * sizeof(uint32_t), sizeof(uint32_t));
                    if (unit == nullptr) break;
                    uint32_t value = 0;
                    std::memcpy(&value, unit, sizeof(value));
                    if (value == 0) break;
                    ++length;
                }
                frame.generalPurpose[0] = static_cast<uint64_t>(length);
                return core::Status::ok();
            }
            if (symbol == "mbstowcs" || symbol == "wcstombs") {
                const bool toWide = symbol == "mbstowcs";
                const uint64_t destination = frame.generalPurpose[0];
                const uint64_t source = frame.generalPurpose[1];
                const size_t limit = static_cast<size_t>(frame.generalPurpose[2]);
                if (source == 0) {
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                if (toWide) {
                    std::string input;
                    auto status = readGuestCString(frame, source, input,
                                                   "mbstowcs input");
                    if (!status) return status;
                    std::vector<uint32_t> wide;
                    for (size_t index = 0; index < input.size();) {
                        const unsigned char lead = static_cast<unsigned char>(input[index]);
                        uint32_t codepoint = 0;
                        size_t extra = 0;
                        if (lead < 0x80) { codepoint = lead; extra = 0; }
                        else if ((lead & 0xE0) == 0xC0) { codepoint = lead & 0x1F; extra = 1; }
                        else if ((lead & 0xF0) == 0xE0) { codepoint = lead & 0x0F; extra = 2; }
                        else if ((lead & 0xF8) == 0xF0) { codepoint = lead & 0x07; extra = 3; }
                        else { setDarwinErrno(state, kDarwinEILSEQ); frame.generalPurpose[0] = ~uint64_t{0}; return core::Status::ok(); }
                        if (index + extra >= input.size()) { setDarwinErrno(state, kDarwinEILSEQ); frame.generalPurpose[0] = ~uint64_t{0}; return core::Status::ok(); }
                        for (size_t k = 1; k <= extra; ++k) {
                            const unsigned char next = static_cast<unsigned char>(input[index + k]);
                            if ((next & 0xC0) != 0x80) { setDarwinErrno(state, kDarwinEILSEQ); frame.generalPurpose[0] = ~uint64_t{0}; return core::Status::ok(); }
                            codepoint = (codepoint << 6) | (next & 0x3F);
                        }
                        index += extra + 1;
                        wide.push_back(codepoint);
                    }
                    if (destination == 0) {
                        frame.generalPurpose[0] = wide.size();
                        return core::Status::ok();
                    }
                    const size_t count = (std::min)(wide.size(), limit);
                    if (count != 0) {
                        auto* out = writableGuestBytes(frame, destination, count * sizeof(uint32_t));
                        if (out == nullptr) {
                            return core::Status::error(core::StatusCode::InvalidFormat,
                                                       "mbstowcs destination is not writable");
                        }
                        std::memcpy(out, wide.data(), count * sizeof(uint32_t));
                    }
                    frame.generalPurpose[0] = count;
                    return core::Status::ok();
                }
                std::vector<uint32_t> wide;
                for (size_t index = 0; index < (1U << 20); ++index) {
                    const auto* unit = readableGuestBytes(
                        frame, source + index * sizeof(uint32_t), sizeof(uint32_t));
                    if (unit == nullptr) {
                        return core::Status::error(core::StatusCode::InvalidFormat,
                                                   "wcstombs source is unreadable");
                    }
                    uint32_t value = 0;
                    std::memcpy(&value, unit, sizeof(value));
                    if (value == 0) break;
                    wide.push_back(value);
                }
                std::string utf8;
                for (const uint32_t codepoint : wide) {
                    if (codepoint < 0x80) {
                        utf8.push_back(static_cast<char>(codepoint));
                    } else if (codepoint < 0x800) {
                        utf8.push_back(static_cast<char>(0xC0 | (codepoint >> 6)));
                        utf8.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
                    } else if (codepoint < 0x10000) {
                        utf8.push_back(static_cast<char>(0xE0 | (codepoint >> 12)));
                        utf8.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
                        utf8.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
                    } else {
                        utf8.push_back(static_cast<char>(0xF0 | (codepoint >> 18)));
                        utf8.push_back(static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F)));
                        utf8.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
                        utf8.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
                    }
                }
                if (destination == 0) {
                    frame.generalPurpose[0] = utf8.size();
                    return core::Status::ok();
                }
                const size_t count = (std::min)(utf8.size(), limit);
                if (count != 0) {
                    auto status = writeGuestValue(frame, destination, utf8.data(), count,
                                                  "wcstombs destination");
                    if (!status) return status;
                }
                frame.generalPurpose[0] = count;
                return core::Status::ok();
            }
            if (symbol == "feof") {
                const uint64_t token = frame.generalPurpose[0];
                FILE* stream = token == 0 ? nullptr : hostStream(token);
                frame.generalPurpose[0] =
                    stream != nullptr && std::feof(stream) != 0 ? 1 : 0;
                return core::Status::ok();
            }
            if (symbol == "fileno") {
                const uint64_t token = frame.generalPurpose[0];
                FILE* stream = token == 0 ? nullptr : hostStream(token);
                frame.generalPurpose[0] = stream == nullptr
                    ? ~uint64_t{0}
                    : static_cast<uint64_t>(static_cast<int64_t>(_fileno(stream)));
                return core::Status::ok();
            }
            if (symbol == "fgets") {
                const uint64_t buffer = frame.generalPurpose[0];
                const int size = static_cast<int>(std::min<int64_t>(
                    static_cast<int64_t>(frame.generalPurpose[1]), INT_MAX));
                const uint64_t token = frame.generalPurpose[2];
                FILE* stream = token == 0 ? nullptr : hostStream(token);
                if (buffer == 0 || size <= 1 || stream == nullptr) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                auto* out = writableGuestBytes(frame, buffer, static_cast<size_t>(size));
                if (out == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "fgets buffer is not writable");
                }
                char* result = std::fgets(reinterpret_cast<char*>(out), size, stream);
                frame.generalPurpose[0] = result != nullptr ? buffer : 0;
                return core::Status::ok();
            }
            if (symbol == "sprintf") {
                const uint64_t destination = frame.generalPurpose[0];
                std::string format;
                auto status = readGuestCString(frame, frame.generalPurpose[1], format,
                                               "sprintf format");
                if (!status) return status;
                std::string output;
                size_t argumentIndex = 2;
                for (size_t index = 0; index < format.size(); ++index) {
                    if (format[index] != '%' || index + 1 >= format.size()) {
                        output.push_back(format[index]);
                        continue;
                    }
                    const char specifier = format[++index];
                    if (specifier == '%') { output.push_back('%'); continue; }
                    if (argumentIndex >= 8) { output.push_back('%'); output.push_back(specifier); continue; }
                    const uint64_t argument = frame.generalPurpose[argumentIndex++];
                    char scratch[64];
                    if (specifier == 's') {
                        std::string text;
                        if (argument != 0) (void)readGuestCString(frame, argument, text, "sprintf %s");
                        output += text;
                    } else if (specifier == 'd' || specifier == 'i') {
                        std::snprintf(scratch, sizeof(scratch), "%lld",
                                      static_cast<long long>(static_cast<int64_t>(argument)));
                        output += scratch;
                    } else if (specifier == 'u') {
                        std::snprintf(scratch, sizeof(scratch), "%llu",
                                      static_cast<unsigned long long>(argument));
                        output += scratch;
                    } else if (specifier == 'x' || specifier == 'X' || specifier == 'p') {
                        std::snprintf(scratch, sizeof(scratch), "%llx",
                                      static_cast<unsigned long long>(argument));
                        output += scratch;
                    } else if (specifier == 'c') {
                        output.push_back(static_cast<char>(argument & 0xFF));
                    } else {
                        output.push_back('%');
                        output.push_back(specifier);
                    }
                }
                if (destination != 0) {
                    auto writeStatus = writeGuestValue(
                        frame, destination, output.c_str(), output.size() + 1,
                        "sprintf destination");
                    if (!writeStatus) return writeStatus;
                }
                frame.generalPurpose[0] = output.size();
                return core::Status::ok();
            }
            if (symbol == "vdprintf") {
                const int fd = static_cast<int>(frame.generalPurpose[0]);
                std::string format;
                auto status = readGuestCString(frame, frame.generalPurpose[1], format,
                                               "vdprintf format");
                if (!status) return status;
                if (fd == 1 || fd == 2) {
                    FILE* stream = fd == 1 ? stdout : stderr;
                    std::fwrite(format.data(), 1, format.size(), stream);
                    std::fflush(stream);
                }
                frame.generalPurpose[0] = format.size();
                return core::Status::ok();
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }, guestAddress);
}

namespace {
int darwinErrnoFromWin32Error(DWORD error) noexcept {
    switch (error) {
        case ERROR_FILE_NOT_FOUND:
        case ERROR_PATH_NOT_FOUND:
        case ERROR_INVALID_NAME:
        case ERROR_BAD_NETPATH:
            return kDarwinENOENT;
        case ERROR_ACCESS_DENIED:
        case ERROR_SHARING_VIOLATION:
        case ERROR_LOCK_VIOLATION:
            return kDarwinEACCES;
        case ERROR_ALREADY_EXISTS:
        case ERROR_FILE_EXISTS:
            return kDarwinEEXIST;
        case ERROR_DIR_NOT_EMPTY:
            return 66;  // ENOTEMPTY
        case ERROR_INVALID_PARAMETER:
            return kDarwinEINVAL;
        case ERROR_DISK_FULL:
        case ERROR_HANDLE_DISK_FULL:
            return kDarwinENOSPC;
        case ERROR_TOO_MANY_OPEN_FILES:
            return kDarwinEMFILE;
        case ERROR_NOT_ENOUGH_MEMORY:
        case ERROR_OUTOFMEMORY:
            return kDarwinENOMEM;
        case ERROR_DIRECTORY:
            return kDarwinENOTDIR;
        case ERROR_WRITE_PROTECT:
            return 30;  // EROFS
        default:
            return kDarwinEIO;
    }
}

int darwinErrnoFromErrorCode(const std::error_code& error) noexcept {
    if (!error) return 0;
    if (error == std::errc::no_such_file_or_directory) return kDarwinENOENT;
    if (error == std::errc::file_exists) return kDarwinEEXIST;
    if (error == std::errc::directory_not_empty) return 66;
    if (error == std::errc::not_a_directory) return kDarwinENOTDIR;
    if (error == std::errc::is_a_directory) return kDarwinEISDIR;
    if (error == std::errc::permission_denied) return kDarwinEACCES;
    return darwinErrnoFromHost(error.value());
}

std::string resolveAtPath(
    const exec::AArch64GuestServiceCallFrame& frame,
    int directoryFd, const std::string& path, bool& ok) {
    ok = true;
    if (!path.empty() && (path[0] == '/' || path[0] == '\\' ||
                          (path.size() >= 2 && path[1] == ':'))) {
        return path;
    }
    if (directoryFd == -2) return path;  // AT_FDCWD
    const intptr_t rawHandle = _get_osfhandle(directoryFd);
    if (rawHandle == -1) { ok = false; return {}; }
    char buffer[4096];
    const DWORD length = GetFinalPathNameByHandleA(
        reinterpret_cast<HANDLE>(rawHandle), buffer, sizeof(buffer),
        FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (length == 0 || length >= sizeof(buffer)) { ok = false; return {}; }
    std::string directory(buffer, length);
    if (directory.rfind("\\\\?\\", 0) == 0) directory.erase(0, 4);
    if (!directory.empty() && directory.back() != '/' && directory.back() != '\\')
        directory.push_back('/');
    return directory + path;
}

int openHostFileWithDarwinFlags(
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    const std::string& path, int flags, int mode) {
    int hostFlags = _O_BINARY;
    switch (flags & kDarwinOAccMode) {
        case 0: hostFlags |= _O_RDONLY; break;
        case kDarwinOWriteOnly: hostFlags |= _O_WRONLY; break;
        case kDarwinOReadWrite: hostFlags |= _O_RDWR; break;
        default:
            setDarwinErrno(state, kDarwinEINVAL);
            return -1;
    }
    if ((flags & kDarwinOAppend) != 0) hostFlags |= _O_APPEND;
    if ((flags & kDarwinOCreate) != 0) hostFlags |= _O_CREAT;
    if ((flags & kDarwinOTruncate) != 0) hostFlags |= _O_TRUNC;
    if ((flags & kDarwinOExclusive) != 0) hostFlags |= _O_EXCL;
    if ((flags & kDarwinOCloExec) != 0) hostFlags |= _O_NOINHERIT;
    if ((flags & kDarwinONoFollow) != 0 && hostPathIsReparsePoint(path)) {
        setDarwinErrno(state, kDarwinELOOP);
        return -1;
    }
    if ((flags & kDarwinODirectory) != 0 && !hostPathIsDirectory(path)) {
        setDarwinErrno(state,
                       GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES
                           ? kDarwinENOTDIR : kDarwinENOENT);
        return -1;
    }
    const int hostMode = _S_IREAD |
        (((mode & 0200) != 0 || (flags & kDarwinOCreate) == 0)
             ? _S_IWRITE : 0);
    errno = 0;
    const int descriptor = _open(path.c_str(), hostFlags, hostMode);
    if (descriptor < 0) {
        setDarwinErrno(state, darwinErrnoFromHost(errno));
        return -1;
    }
    return descriptor;
}

bool copyFileTimes(const std::string& source, const std::string& target) {
    const HANDLE sourceHandle = CreateFileA(
        source.c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (sourceHandle == INVALID_HANDLE_VALUE) return false;
    FILETIME creation{}, access{}, write{};
    const bool read = GetFileTime(sourceHandle, &creation, &access, &write) != FALSE;
    CloseHandle(sourceHandle);
    if (!read) return false;
    const HANDLE targetHandle = CreateFileA(
        target.c_str(), FILE_WRITE_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (targetHandle == INVALID_HANDLE_VALUE) return false;
    const bool written = SetFileTime(targetHandle, nullptr, &access, &write) != FALSE;
    CloseHandle(targetHandle);
    return written;
}

bool copyFileTimestampsByHandle(HANDLE source, HANDLE target) {
    FILETIME creation{}, access{}, write{};
    if (!GetFileTime(source, &creation, &access, &write)) return false;
    return SetFileTime(target, nullptr, &access, &write) != FALSE;
}
}  // namespace

core::Status bindDarwinFileExtras(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(identity));
    return bindWin32ProviderCall("libSystem", identity, bridge,
        [state, symbol](auto& frame) -> core::Status {
            if (symbol == "access") {
                std::string path;
                auto status = readGuestCString(frame, frame.generalPurpose[0], path,
                                               "access path");
                if (!status) return status;
                const int mode = static_cast<int>(frame.generalPurpose[1]);
                const DWORD attributes = GetFileAttributesA(path.c_str());
                if (attributes == INVALID_FILE_ATTRIBUTES) {
                    setDarwinErrno(state, kDarwinENOENT);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                int hostMode = 0;
                if ((mode & 4) != 0) hostMode |= 4;  // R_OK
                if ((mode & 2) != 0) hostMode |= 2;  // W_OK
                if (mode == 0 || mode == 1) hostMode = 0;
                const bool readable = hostMode == 0 ||
                    _access(path.c_str(), hostMode) == 0;
                if (!readable) {
                    setDarwinErrno(state, kDarwinEACCES);
                    frame.generalPurpose[0] = ~uint64_t{0};
                } else {
                    frame.generalPurpose[0] = 0;
                }
                (void)attributes;
                return core::Status::ok();
            }
            if (symbol == "mktemp") {
                const uint64_t templateAddress = frame.generalPurpose[0];
                std::string path;
                auto status = readGuestCString(frame, templateAddress, path,
                                               "mktemp template");
                if (!status) return status;
                if (path.size() < 6 ||
                    path.compare(path.size() - 6, 6, "XXXXXX") != 0) {
                    setDarwinErrno(state, kDarwinEINVAL);
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                static constexpr char kAlphabet[] =
                    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
                std::string candidate = path;
                std::random_device device;
                bool found = false;
                for (int attempt = 0; attempt < 256; ++attempt) {
                    candidate = path;
                    for (size_t index = 0; index < 6; ++index) {
                        candidate[candidate.size() - 6 + index] =
                            kAlphabet[device() % (sizeof(kAlphabet) - 1)];
                    }
                    if (GetFileAttributesA(candidate.c_str()) == INVALID_FILE_ATTRIBUTES) {
                        found = true;
                        break;
                    }
                }
                if (!found) {
                    setDarwinErrno(state, kDarwinEEXIST);
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                auto writeStatus = writeGuestValue(
                    frame, templateAddress, candidate.c_str(),
                    candidate.size() + 1, "mktemp template");
                if (!writeStatus) return writeStatus;
                frame.generalPurpose[0] = templateAddress;
                return core::Status::ok();
            }
            if (symbol == "chdir") {
                std::string path;
                auto status = readGuestCString(frame, frame.generalPurpose[0], path,
                                               "chdir path");
                if (!status) return status;
                errno = 0;
                if (_chdir(path.c_str()) != 0) {
                    setDarwinErrno(state, darwinErrnoFromHost(errno));
                    frame.generalPurpose[0] = ~uint64_t{0};
                } else {
                    frame.generalPurpose[0] = 0;
                }
                return core::Status::ok();
            }
            if (symbol == "getcwd") {
                char current[4096];
                if (_getcwd(current, sizeof(current)) == nullptr) {
                    setDarwinErrno(state, darwinErrnoFromHost(errno));
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                std::string text = darwinSlashes(current);
                const size_t needed = text.size() + 1;
                const uint64_t buffer = frame.generalPurpose[0];
                const size_t capacity = static_cast<size_t>(frame.generalPurpose[1]);
                if (buffer == 0) {
                    const uint64_t allocated =
                        state->primitives.allocateGuestMemory(needed);
                    if (allocated == 0) {
                        setDarwinErrno(state, kDarwinENOMEM);
                        frame.generalPurpose[0] = 0;
                        return core::Status::ok();
                    }
                    std::memcpy(reinterpret_cast<void*>(allocated), text.c_str(),
                                needed);
                    frame.generalPurpose[0] = allocated;
                    return core::Status::ok();
                }
                if (capacity < needed) {
                    setDarwinErrno(state, kDarwinERANGE);
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                auto writeStatus = writeGuestValue(frame, buffer, text.c_str(),
                                                   needed, "getcwd buffer");
                if (!writeStatus) return writeStatus;
                frame.generalPurpose[0] = buffer;
                return core::Status::ok();
            }
            if (symbol == "mkdir") {
                std::string path;
                auto status = readGuestCString(frame, frame.generalPurpose[0], path,
                                               "mkdir path");
                if (!status) return status;
                errno = 0;
                if (_mkdir(path.c_str()) != 0) {
                    setDarwinErrno(state, darwinErrnoFromHost(errno));
                    frame.generalPurpose[0] = ~uint64_t{0};
                } else {
                    frame.generalPurpose[0] = 0;
                }
                return core::Status::ok();
            }
            if (symbol == "rmdir") {
                std::string path;
                auto status = readGuestCString(frame, frame.generalPurpose[0], path,
                                               "rmdir path");
                if (!status) return status;
                if (RemoveDirectoryA(path.c_str())) {
                    frame.generalPurpose[0] = 0;
                } else {
                    const DWORD error = GetLastError();
                    setDarwinErrno(state, darwinErrnoFromWin32Error(error));
                    frame.generalPurpose[0] = ~uint64_t{0};
                }
                return core::Status::ok();
            }
            if (symbol == "rename") {
                std::string from;
                std::string to;
                auto status = readGuestCString(frame, frame.generalPurpose[0], from,
                                               "rename source");
                if (!status) return status;
                status = readGuestCString(frame, frame.generalPurpose[1], to,
                                          "rename destination");
                if (!status) return status;
                if (MoveFileExA(from.c_str(), to.c_str(),
                                MOVEFILE_REPLACE_EXISTING)) {
                    frame.generalPurpose[0] = 0;
                } else {
                    setDarwinErrno(state, darwinErrnoFromWin32Error(GetLastError()));
                    frame.generalPurpose[0] = ~uint64_t{0};
                }
                return core::Status::ok();
            }
            if (symbol == "renameat") {
                const int fromFd = static_cast<int>(frame.generalPurpose[0]);
                const int toFd = static_cast<int>(frame.generalPurpose[2]);
                std::string from;
                std::string to;
                auto status = readGuestCString(frame, frame.generalPurpose[1], from,
                                               "renameat source");
                if (!status) return status;
                status = readGuestCString(frame, frame.generalPurpose[3], to,
                                          "renameat destination");
                if (!status) return status;
                bool ok = false;
                from = resolveAtPath(frame, fromFd, from, ok);
                if (!ok) { setDarwinErrno(state, kDarwinEBADF); frame.generalPurpose[0] = ~uint64_t{0}; return core::Status::ok(); }
                to = resolveAtPath(frame, toFd, to, ok);
                if (!ok) { setDarwinErrno(state, kDarwinEBADF); frame.generalPurpose[0] = ~uint64_t{0}; return core::Status::ok(); }
                if (MoveFileExA(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                    frame.generalPurpose[0] = 0;
                } else {
                    setDarwinErrno(state, darwinErrnoFromWin32Error(GetLastError()));
                    frame.generalPurpose[0] = ~uint64_t{0};
                }
                return core::Status::ok();
            }
            if (symbol == "unlinkat") {
                const int dirFd = static_cast<int>(frame.generalPurpose[0]);
                std::string path;
                auto status = readGuestCString(frame, frame.generalPurpose[1], path,
                                               "unlinkat path");
                if (!status) return status;
                bool ok = false;
                path = resolveAtPath(frame, dirFd, path, ok);
                if (!ok) { setDarwinErrno(state, kDarwinEBADF); frame.generalPurpose[0] = ~uint64_t{0}; return core::Status::ok(); }
                const int flags = static_cast<int>(frame.generalPurpose[2]);
                bool removed = false;
                if ((flags & 0x80) != 0) {  // AT_REMOVEDIR
                    removed = RemoveDirectoryA(path.c_str()) != FALSE;
                } else {
                    const DWORD attributes = GetFileAttributesA(path.c_str());
                    if (attributes != INVALID_FILE_ATTRIBUTES &&
                        (attributes & FILE_ATTRIBUTE_READONLY) != 0) {
                        SetFileAttributesA(path.c_str(),
                                           attributes & ~FILE_ATTRIBUTE_READONLY);
                    }
                    removed = DeleteFileA(path.c_str()) != FALSE;
                }
                if (removed) {
                    frame.generalPurpose[0] = 0;
                } else {
                    setDarwinErrno(state, darwinErrnoFromWin32Error(GetLastError()));
                    frame.generalPurpose[0] = ~uint64_t{0};
                }
                return core::Status::ok();
            }
            if (symbol == "link") {
                std::string existing;
                std::string link;
                auto status = readGuestCString(frame, frame.generalPurpose[0], existing,
                                               "link source");
                if (!status) return status;
                status = readGuestCString(frame, frame.generalPurpose[1], link,
                                          "link destination");
                if (!status) return status;
                if (CreateHardLinkA(link.c_str(), existing.c_str(), nullptr)) {
                    frame.generalPurpose[0] = 0;
                } else {
                    setDarwinErrno(state, darwinErrnoFromWin32Error(GetLastError()));
                    frame.generalPurpose[0] = ~uint64_t{0};
                }
                return core::Status::ok();
            }
            if (symbol == "symlink") {
                std::string target;
                std::string link;
                auto status = readGuestCString(frame, frame.generalPurpose[0], target,
                                               "symlink target");
                if (!status) return status;
                status = readGuestCString(frame, frame.generalPurpose[1], link,
                                          "symlink path");
                if (!status) return status;
                std::error_code error;
                const DWORD attributes = GetFileAttributesA(target.c_str());
                if (attributes != INVALID_FILE_ATTRIBUTES &&
                    (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                    std::filesystem::create_directory_symlink(target, link, error);
                } else {
                    std::filesystem::create_symlink(target, link, error);
                }
                if (error) {
                    setDarwinErrno(state, darwinErrnoFromErrorCode(error));
                    frame.generalPurpose[0] = ~uint64_t{0};
                } else {
                    frame.generalPurpose[0] = 0;
                }
                return core::Status::ok();
            }
            if (symbol == "readlink") {
                std::string path;
                auto status = readGuestCString(frame, frame.generalPurpose[0], path,
                                               "readlink path");
                if (!status) return status;
                std::error_code error;
                const auto target = std::filesystem::read_symlink(path, error);
                if (error) {
                    setDarwinErrno(state, darwinErrnoFromErrorCode(error));
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                const std::string text = target.string();
                size_t capacity = static_cast<size_t>(frame.generalPurpose[2]);
                const size_t count = (std::min)(text.size(), capacity);
                if (count != 0) {
                    auto writeStatus = writeGuestValue(
                        frame, frame.generalPurpose[1], text.data(), count,
                        "readlink buffer");
                    if (!writeStatus) return writeStatus;
                }
                frame.generalPurpose[0] = count;
                return core::Status::ok();
            }
            if (symbol == "fchmod") {
                const int descriptor = static_cast<int>(frame.generalPurpose[0]);
                const int mode = static_cast<int>(frame.generalPurpose[1]);
                const intptr_t rawHandle = _get_osfhandle(descriptor);
                if (rawHandle == -1) {
                    setDarwinErrno(state, kDarwinEBADF);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                char buffer[4096];
                const DWORD length = GetFinalPathNameByHandleA(
                    reinterpret_cast<HANDLE>(rawHandle), buffer, sizeof(buffer),
                    FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
                if (length == 0 || length >= sizeof(buffer)) {
                    setDarwinErrno(state, kDarwinEIO);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                std::string path(buffer, length);
                if (path.rfind("\\\\?\\", 0) == 0) path.erase(0, 4);
                const DWORD attributes = GetFileAttributesA(path.c_str());
                if (attributes == INVALID_FILE_ATTRIBUTES) {
                    setDarwinErrno(state, darwinErrnoFromWin32Error(GetLastError()));
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                DWORD updated = attributes;
                if ((mode & 0200) == 0) updated |= FILE_ATTRIBUTE_READONLY;
                else updated &= ~FILE_ATTRIBUTE_READONLY;
                if (!SetFileAttributesA(path.c_str(), updated)) {
                    setDarwinErrno(state, darwinErrnoFromWin32Error(GetLastError()));
                    frame.generalPurpose[0] = ~uint64_t{0};
                } else {
                    frame.generalPurpose[0] = 0;
                }
                return core::Status::ok();
            }
            if (symbol == "chown" || symbol == "chflags") {
                std::string path;
                auto status = readGuestCString(frame, frame.generalPurpose[0], path,
                                               "chown path");
                if (!status) return status;
                frame.generalPurpose[0] =
                    GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES
                        ? 0 : ~uint64_t{0};
                if (frame.generalPurpose[0] != 0) setDarwinErrno(state, kDarwinENOENT);
                return core::Status::ok();
            }
            if (symbol == "fsync") {
                const int descriptor = static_cast<int>(frame.generalPurpose[0]);
                if (_commit(descriptor) != 0) {
                    setDarwinErrno(state, darwinErrnoFromHost(errno));
                    frame.generalPurpose[0] = ~uint64_t{0};
                } else {
                    frame.generalPurpose[0] = 0;
                }
                return core::Status::ok();
            }
            if (symbol == "openat") {
                const int dirFd = static_cast<int>(frame.generalPurpose[0]);
                std::string path;
                auto status = readGuestCString(frame, frame.generalPurpose[1], path,
                                               "openat path");
                if (!status) return status;
                bool ok = false;
                path = resolveAtPath(frame, dirFd, path, ok);
                if (!ok) {
                    setDarwinErrno(state, kDarwinEBADF);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                const int descriptor = openHostFileWithDarwinFlags(
                    state, path, static_cast<int>(frame.generalPurpose[2]),
                    static_cast<int>(frame.generalPurpose[3]));
                frame.generalPurpose[0] = descriptor < 0
                    ? ~uint64_t{0} : static_cast<uint64_t>(descriptor);
                return core::Status::ok();
            }
            if (symbol == "fstatat") {
                const int dirFd = static_cast<int>(frame.generalPurpose[0]);
                std::string path;
                auto status = readGuestCString(frame, frame.generalPurpose[1], path,
                                               "fstatat path");
                if (!status) return status;
                bool ok = false;
                path = resolveAtPath(frame, dirFd, path, ok);
                if (!ok) {
                    setDarwinErrno(state, kDarwinEBADF);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                Win32HostStat host{};
                errno = 0;
                if (_stat64(path.c_str(), &host) != 0) {
                    setDarwinErrno(state, darwinErrnoFromHost(errno));
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                const int flags = static_cast<int>(frame.generalPurpose[3]);
                const bool symbolicLink = (flags & 0x20) != 0 &&
                    hostPathIsReparsePoint(path);
                auto* out = writableGuestBytes(frame, frame.generalPurpose[2],
                                               kDarwinStatSize);
                if (out == nullptr) return invalidGuestMemory("fstatat");
                storeDarwinStat(out, host, symbolicLink);
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "utimes") {
                std::string path;
                auto status = readGuestCString(frame, frame.generalPurpose[0], path,
                                               "utimes path");
                if (!status) return status;
                const HANDLE handle = CreateFileA(
                    path.c_str(), FILE_WRITE_ATTRIBUTES,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
                if (handle == INVALID_HANDLE_VALUE) {
                    setDarwinErrno(state, darwinErrnoFromWin32Error(GetLastError()));
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                FILETIME accessTime{};
                FILETIME modifyTime{};
                const uint64_t times = frame.generalPurpose[1];
                if (times == 0) {
                    GetSystemTimeAsFileTime(&accessTime);
                    modifyTime = accessTime;
                } else {
                    const auto* raw = readableGuestBytes(frame, times, 32);
                    if (raw == nullptr) {
                        CloseHandle(handle);
                        return core::Status::error(
                            core::StatusCode::InvalidFormat,
                            "utimes time array is outside readable guest memory");
                    }
                    int64_t seconds[2] = {0, 0};
                    int32_t micros[2] = {0, 0};
                    std::memcpy(&seconds[0], raw, sizeof(int64_t));
                    std::memcpy(&micros[0], raw + 8, sizeof(int32_t));
                    std::memcpy(&seconds[1], raw + 16, sizeof(int64_t));
                    std::memcpy(&micros[1], raw + 24, sizeof(int32_t));
                    auto toFileTime = [](int64_t sec, int32_t usec, FILETIME& out) {
                        const uint64_t ticks =
                            static_cast<uint64_t>(sec + 11644473600LL) *
                                10000000ULL +
                            static_cast<uint64_t>(usec) * 10ULL;
                        out.dwLowDateTime = static_cast<DWORD>(ticks & 0xFFFFFFFFULL);
                        out.dwHighDateTime = static_cast<DWORD>(ticks >> 32);
                    };
                    toFileTime(seconds[0], micros[0], accessTime);
                    toFileTime(seconds[1], micros[1], modifyTime);
                }
                const BOOL changed = SetFileTime(handle, nullptr, &accessTime,
                                                 &modifyTime);
                const DWORD error = changed ? 0 : GetLastError();
                CloseHandle(handle);
                if (!changed) {
                    setDarwinErrno(state, darwinErrnoFromWin32Error(error));
                    frame.generalPurpose[0] = ~uint64_t{0};
                } else {
                    frame.generalPurpose[0] = 0;
                }
                return core::Status::ok();
            }
            if (symbol == "fcntl") {
                const int descriptor = static_cast<int>(frame.generalPurpose[0]);
                const int command = static_cast<int>(frame.generalPurpose[1]);
                const uint64_t argument = frame.generalPurpose[2];
                if (command == 0 || command == 67) {  // F_DUPFD / F_DUPFD_CLOEXEC
                    const int duplicate = _dup(descriptor);
                    if (duplicate < 0) {
                        setDarwinErrno(state, darwinErrnoFromHost(errno));
                        frame.generalPurpose[0] = ~uint64_t{0};
                    } else {
                        frame.generalPurpose[0] = static_cast<uint64_t>(duplicate);
                    }
                    return core::Status::ok();
                }
                if (command == 1 || command == 2 || command == 3 ||
                    command == 4 || command == 48) {
                    // F_GETFD/F_SETFD/F_GETFL/F_SETFL/F_NOCACHE: descriptors
                    // are blocking by default and have no close-on-exec bit
                    // worth modelling for a single-process guest.
                    frame.generalPurpose[0] = command == 3 ? 0 : 0;
                    return core::Status::ok();
                }
                if (command == 50) {  // F_GETPATH
                    const intptr_t rawHandle = _get_osfhandle(descriptor);
                    if (rawHandle == -1 || argument == 0) {
                        setDarwinErrno(state, kDarwinEBADF);
                        frame.generalPurpose[0] = ~uint64_t{0};
                        return core::Status::ok();
                    }
                    char buffer[1024];
                    const DWORD length = GetFinalPathNameByHandleA(
                        reinterpret_cast<HANDLE>(rawHandle), buffer, sizeof(buffer),
                        FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
                    if (length == 0 || length >= sizeof(buffer)) {
                        setDarwinErrno(state, kDarwinEIO);
                        frame.generalPurpose[0] = ~uint64_t{0};
                        return core::Status::ok();
                    }
                    std::string path(buffer, length);
                    if (path.rfind("\\\\?\\", 0) == 0) path.erase(0, 4);
                    path = darwinSlashes(path);
                    auto writeStatus = writeGuestValue(
                        frame, argument, path.c_str(), path.size() + 1,
                        "fcntl F_GETPATH buffer");
                    if (!writeStatus) return writeStatus;
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                setDarwinErrno(state, kDarwinEINVAL);
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol == "ioctl") {
                setDarwinErrno(state, kDarwinENOTTY);
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol == "sem_open") {
                setDarwinErrno(state, kDarwinENOSYS);
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol == "posix_madvise") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "quotactl") {
                setDarwinErrno(state, kDarwinENOTSUP);
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol == "sysdir_start_search_path_enumeration" ||
                symbol == "sysdir_get_next_search_path_enumeration") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "getxattr" || symbol == "fgetxattr") {
                setDarwinErrno(state, kDarwinENOATTR);
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol == "setxattr" || symbol == "fsetxattr") {
                setDarwinErrno(state, kDarwinENOTSUP);
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol == "listxattr") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "statfs") {
                std::string path;
                auto status = readGuestCString(frame, frame.generalPurpose[0], path,
                                               "statfs path");
                if (!status) return status;
                if (GetFileAttributesA(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
                    setDarwinErrno(state, kDarwinENOENT);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                ULARGE_INTEGER available{}, total{}, freeBytes{};
                if (!GetDiskFreeSpaceExA(path.c_str(), &available, &total,
                                         &freeBytes)) {
                    setDarwinErrno(state, darwinErrnoFromWin32Error(GetLastError()));
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                auto* out = writableGuestBytes(frame, frame.generalPurpose[1], 2168);
                if (out == nullptr) return invalidGuestMemory("statfs");
                std::memset(out, 0, 2168);
                const uint64_t blockSize = 4096;
                writeLittle32(out, 0, static_cast<uint32_t>(blockSize));  // f_bsize
                writeLittle32(out, 4, static_cast<uint32_t>(blockSize));  // f_iosize
                writeLittle64(out, 8, total.QuadPart / blockSize);        // f_blocks
                writeLittle64(out, 16, freeBytes.QuadPart / blockSize);   // f_bfree
                writeLittle64(out, 24, available.QuadPart / blockSize);   // f_bavail
                writeLittle32(out, 56, kDarwinInteractiveUid);            // f_owner
                std::memcpy(out + 72, "apfs", 5);                         // f_fstypename
                std::string mount = darwinSlashes(path);
                std::memcpy(out + 88, mount.c_str(),
                            (std::min)(mount.size(), size_t{1023}));
                std::memcpy(out + 1112, "apfs", 5);                       // f_mntfromname
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "getattrlist") {
                std::string path;
                auto status = readGuestCString(frame, frame.generalPurpose[0], path,
                                               "getattrlist path");
                if (!status) return status;
                const auto* attrList = readableGuestBytes(
                    frame, frame.generalPurpose[1], 24);
                if (attrList == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "getattrlist attrlist is unreadable");
                }
                uint32_t commonAttributes = 0;
                std::memcpy(&commonAttributes, attrList + 4, sizeof(commonAttributes));
                if ((commonAttributes & 0x08000000U) == 0) {  // ATTR_CMN_FULLPATH
                    setDarwinErrno(state, kDarwinENOTSUP);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                if (GetFileAttributesA(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
                    setDarwinErrno(state, kDarwinENOENT);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                char fullPath[4096];
                const DWORD length = GetFullPathNameA(
                    path.c_str(), sizeof(fullPath), fullPath, nullptr);
                if (length == 0 || length >= sizeof(fullPath)) {
                    setDarwinErrno(state, kDarwinEIO);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                const std::string resolved = darwinSlashes(std::string(fullPath, length));
                const size_t pathBytes = resolved.size() + 1;
                const size_t totalBytes = 4 + 8 + pathBytes;
                const size_t bufferSize = static_cast<size_t>(frame.generalPurpose[3]);
                if (bufferSize < totalBytes) {
                    setDarwinErrno(state, kDarwinERANGE);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                auto* out = writableGuestBytes(frame, frame.generalPurpose[2],
                                               totalBytes);
                if (out == nullptr) return invalidGuestMemory("getattrlist");
                writeLittle32(out, 0, static_cast<uint32_t>(totalBytes));
                writeLittle32(out, 4, 8U);  // attr_dataoffset from attrreference_t
                writeLittle32(out, 8, static_cast<uint32_t>(pathBytes));
                std::memcpy(out + 12, resolved.c_str(), pathBytes);
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "copyfile" || symbol == "fcopyfile") {
                const bool fromDescriptors = symbol == "fcopyfile";
                const uint32_t flags = fromDescriptors
                    ? static_cast<uint32_t>(frame.generalPurpose[3])
                    : static_cast<uint32_t>(frame.generalPurpose[3]);
                const bool copyData = (flags & 8U) != 0;    // COPYFILE_DATA
                const bool copyMeta = (flags & 7U) != 0;    // STAT|XATTR|ACL
                const bool exclusive = (flags & 131072U) != 0;  // COPYFILE_EXCL
                const bool noFollow = (flags & 786432U) != 0;   // COPYFILE_NOFOLLOW
                if (fromDescriptors) {
                    const int fromFd = static_cast<int>(frame.generalPurpose[0]);
                    const int toFd = static_cast<int>(frame.generalPurpose[1]);
                    const intptr_t fromHandle = _get_osfhandle(fromFd);
                    const intptr_t toHandle = _get_osfhandle(toFd);
                    if (fromHandle == -1 || toHandle == -1) {
                        setDarwinErrno(state, kDarwinEBADF);
                        frame.generalPurpose[0] = ~uint64_t{0};
                        return core::Status::ok();
                    }
                    if ((flags & 8U) != 0) {
                        _lseeki64(fromFd, 0, SEEK_SET);
                        _lseeki64(toFd, 0, SEEK_SET);
                        std::vector<uint8_t> buffer(65536);
                        for (;;) {
                            const int got = _read(fromFd, buffer.data(),
                                                  static_cast<unsigned int>(buffer.size()));
                            if (got < 0) {
                                setDarwinErrno(state, darwinErrnoFromHost(errno));
                                frame.generalPurpose[0] = ~uint64_t{0};
                                return core::Status::ok();
                            }
                            if (got == 0) break;
                            int offset = 0;
                            while (offset < got) {
                                const int written = _write(toFd, buffer.data() + offset,
                                                           static_cast<unsigned int>(got - offset));
                                if (written <= 0) {
                                    setDarwinErrno(state, darwinErrnoFromHost(errno));
                                    frame.generalPurpose[0] = ~uint64_t{0};
                                    return core::Status::ok();
                                }
                                offset += written;
                            }
                        }
                    }
                    if ((flags & 2U) != 0) {  // COPYFILE_STAT
                        copyFileTimestampsByHandle(reinterpret_cast<HANDLE>(fromHandle),
                                                   reinterpret_cast<HANDLE>(toHandle));
                    }
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                std::string from;
                std::string to;
                auto status = readGuestCString(frame, frame.generalPurpose[0], from,
                                               "copyfile source");
                if (!status) return status;
                status = readGuestCString(frame, frame.generalPurpose[1], to,
                                          "copyfile destination");
                if (!status) return status;
                const DWORD sourceAttributes = GetFileAttributesA(from.c_str());
                if (sourceAttributes == INVALID_FILE_ATTRIBUTES) {
                    setDarwinErrno(state, darwinErrnoFromWin32Error(GetLastError()));
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                const DWORD destinationAttributes = GetFileAttributesA(to.c_str());
                if (exclusive && destinationAttributes != INVALID_FILE_ATTRIBUTES) {
                    setDarwinErrno(state, kDarwinEEXIST);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                if ((sourceAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 &&
                    noFollow) {
                    std::error_code error;
                    const auto linkTarget = std::filesystem::read_symlink(from, error);
                    if (error) {
                        setDarwinErrno(state, darwinErrnoFromErrorCode(error));
                        frame.generalPurpose[0] = ~uint64_t{0};
                        return core::Status::ok();
                    }
                    const bool directoryLink =
                        (sourceAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                    if (directoryLink) {
                        std::filesystem::create_directory_symlink(
                            linkTarget, to, error);
                    } else {
                        std::filesystem::create_symlink(linkTarget, to, error);
                    }
                    if (error) {
                        setDarwinErrno(state, darwinErrnoFromErrorCode(error));
                        frame.generalPurpose[0] = ~uint64_t{0};
                    } else {
                        frame.generalPurpose[0] = 0;
                    }
                    return core::Status::ok();
                }
                if ((sourceAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                    if (destinationAttributes == INVALID_FILE_ATTRIBUTES) {
                        if (!CreateDirectoryA(to.c_str(), nullptr)) {
                            setDarwinErrno(state,
                                           darwinErrnoFromWin32Error(GetLastError()));
                            frame.generalPurpose[0] = ~uint64_t{0};
                            return core::Status::ok();
                        }
                    }
                    if (copyMeta) copyFileTimes(from, to);
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                std::FILE* source = std::fopen(from.c_str(), "rb");
                if (source == nullptr) {
                    setDarwinErrno(state, darwinErrnoFromHost(errno));
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                std::FILE* destination = nullptr;
                if (copyData) {
                    destination = std::fopen(to.c_str(), "wb");
                } else if (destinationAttributes != INVALID_FILE_ATTRIBUTES) {
                    destination = std::fopen(to.c_str(), "r+b");
                }
                if (destination == nullptr && copyData) {
                    // The exclusive-existence check already ran above.
                    const int hostError = errno;
                    std::fclose(source);
                    setDarwinErrno(state, darwinErrnoFromHost(hostError));
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                if (destination != nullptr && copyData) {
                    std::vector<uint8_t> buffer(65536);
                    for (;;) {
                        const size_t got = std::fread(buffer.data(), 1,
                                                      buffer.size(), source);
                        if (got != 0 &&
                            std::fwrite(buffer.data(), 1, got, destination) != got) {
                            break;
                        }
                        if (got < buffer.size()) break;
                    }
                }
                if (source != nullptr) std::fclose(source);
                if (destination != nullptr) std::fclose(destination);
                if (copyMeta) copyFileTimes(from, to);
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }, guestAddress);
}

namespace {
std::string ftsBasename(const std::string& path) {
    std::string trimmed = path;
    while (trimmed.size() > 1 && (trimmed.back() == '/' || trimmed.back() == '\\'))
        trimmed.pop_back();
    const auto slash = trimmed.find_last_of("/\\");
    return slash == std::string::npos ? trimmed : trimmed.substr(slash + 1);
}

void buildFtsEntries(const std::string& path, const std::string& name, int level,
                     std::vector<Win32FtsEntry>& entries) {
    if (level > 512) return;
    Win32FtsEntry entry;
    entry.path = path;
    entry.name = name;
    entry.level = static_cast<int16_t>(level);
    const DWORD attributes = GetFileAttributesA(path.c_str());
    errno = 0;
    if (_stat64(path.c_str(), &entry.hostStat) == 0) {
        entry.statValid = true;
        entry.ino = static_cast<uint64_t>(entry.hostStat.st_ino);
        entry.dev = static_cast<uint64_t>(entry.hostStat.st_dev);
        entry.nlink = static_cast<uint64_t>(entry.hostStat.st_nlink);
    }
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        entry.info = 10;  // FTS_NS
        entry.error = darwinErrnoFromHost(errno != 0 ? errno : ENOENT);
        entries.push_back(std::move(entry));
        return;
    }
    if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        entry.info = 12;  // FTS_SL
        entries.push_back(std::move(entry));
        return;
    }
    if ((attributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        const bool regular = entry.statValid &&
            (entry.hostStat.st_mode & _S_IFMT) == _S_IFREG;
        entry.info = regular ? 8 : 3;  // FTS_F : FTS_DEFAULT
        entries.push_back(std::move(entry));
        return;
    }
    entry.info = 1;  // FTS_D
    const size_t preIndex = entries.size();
    entries.push_back(std::move(entry));

    std::vector<std::pair<std::string, std::string>> children;
    std::error_code error;
    std::filesystem::directory_iterator iterator(path, error);
    if (error) {
        entries[preIndex].info = 4;  // FTS_DNR
        entries[preIndex].error = darwinErrnoFromErrorCode(error);
        return;
    }
    const std::filesystem::directory_iterator end;
    while (iterator != end) {
        std::error_code nameError;
        const auto nativeName = iterator->path().filename().u8string();
        std::string childName(nativeName.begin(), nativeName.end());
        if (childName != "." && childName != "..") {
            std::string childPath = path;
            if (!childPath.empty() && childPath.back() != '/' &&
                childPath.back() != '\\') {
                childPath.push_back('/');
            }
            childPath += childName;
            children.emplace_back(std::move(childName), std::move(childPath));
        }
        iterator.increment(error);
        if (error) break;
    }
    std::sort(children.begin(), children.end(),
              [](const auto& left, const auto& right) {
                  return left.first < right.first;
              });
    for (const auto& child : children) {
        buildFtsEntries(child.second, child.first, level + 1, entries);
    }
    Win32FtsEntry post;
    post.path = entries[preIndex].path;
    post.name = entries[preIndex].name;
    post.level = entries[preIndex].level;
    post.info = 6;  // FTS_DP
    post.ino = entries[preIndex].ino;
    post.dev = entries[preIndex].dev;
    post.nlink = entries[preIndex].nlink;
    post.statValid = entries[preIndex].statValid;
    post.hostStat = entries[preIndex].hostStat;
    entries[preIndex].postIndex = entries.size();
    entries[preIndex].hasPost = true;
    entries.push_back(std::move(post));
}

core::Status materializeFtsEntry(
    exec::AArch64GuestServiceCallFrame& frame,
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    Win32FtsStream& stream, const Win32FtsEntry& entry,
    uint64_t& outAddress) {
    const auto align8 = [](size_t value) { return (value + 7U) & ~size_t{7U}; };
    const size_t nameLen = entry.name.size();
    const size_t pathLen = entry.path.size();
    constexpr size_t kNameOffset = 104;
    const size_t pathOffset =
        (std::max)(size_t{112}, align8(kNameOffset + nameLen + 1));
    const size_t statOffset = align8(pathOffset + pathLen + 1);
    const size_t total = statOffset + kDarwinStatSize;
    if (total > stream.guestBlockSize) {
        if (stream.guestBlock != 0) {
            state->primitives.releaseGuestMemory(stream.guestBlock);
            stream.guestBlock = 0;
            stream.guestBlockSize = 0;
        }
        const uint64_t block = state->primitives.allocateGuestMemory(total);
        if (block == 0) {
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "fts entry buffer allocation failed");
        }
        stream.guestBlock = block;
        stream.guestBlockSize = total;
    }
    auto* block = writableGuestBytes(frame, stream.guestBlock, total);
    if (block == nullptr) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "fts entry buffer is not writable");
    }
    std::memset(block, 0, total);
    const uint64_t pathAddress =
        stream.guestBlock + static_cast<uint64_t>(pathOffset);
    writeLittle64(block, 40, pathAddress);  // fts_accpath
    writeLittle64(block, 48, pathAddress);  // fts_path
    const int32_t errorValue = entry.error;
    std::memcpy(block + 56, &errorValue, sizeof(errorValue));
    const int32_t symfd = -1;
    std::memcpy(block + 60, &symfd, sizeof(symfd));
    const uint16_t pathLength =
        static_cast<uint16_t>((std::min)(size_t{65535}, pathLen));
    const uint16_t nameLength =
        static_cast<uint16_t>((std::min)(size_t{65535}, nameLen));
    std::memcpy(block + 64, &pathLength, sizeof(pathLength));
    std::memcpy(block + 66, &nameLength, sizeof(nameLength));
    writeLittle64(block, 72, entry.ino);
    const uint32_t devValue = static_cast<uint32_t>(entry.dev);
    std::memcpy(block + 80, &devValue, sizeof(devValue));
    const uint16_t nlinkValue =
        static_cast<uint16_t>((std::min)(uint64_t{65535}, entry.nlink));
    std::memcpy(block + 84, &nlinkValue, sizeof(nlinkValue));
    const int16_t levelValue = entry.level;
    std::memcpy(block + 86, &levelValue, sizeof(levelValue));
    const uint16_t infoValue = entry.info;
    std::memcpy(block + 88, &infoValue, sizeof(infoValue));
    const uint16_t flagsValue = 0;
    std::memcpy(block + 90, &flagsValue, sizeof(flagsValue));
    const uint16_t instrValue = 0;
    std::memcpy(block + 92, &instrValue, sizeof(instrValue));
    if (nameLen != 0) {
        std::memcpy(block + kNameOffset, entry.name.data(),
                    (std::min)(nameLen, total - kNameOffset - 1));
    }
    if (pathLen != 0) {
        std::memcpy(block + pathOffset, entry.path.data(),
                    (std::min)(pathLen, total - pathOffset - 1));
    }
    if (entry.statValid) {
        writeLittle64(block, 96, stream.guestBlock + statOffset);
        storeDarwinStat(block + statOffset, entry.hostStat, entry.info == 12);
    }
    outAddress = stream.guestBlock;
    return core::Status::ok();
}
}  // namespace

core::Status bindDarwinFts(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(identity));
    return bindWin32ProviderCall("libSystem", identity, bridge,
        [state, symbol](auto& frame) -> core::Status {
            if (symbol == "fts_open") {
                std::vector<std::string> roots;
                const uint64_t list = frame.generalPurpose[0];
                if (list == 0) {
                    setDarwinErrno(state, kDarwinEINVAL);
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                for (size_t index = 0; index < 4096; ++index) {
                    const auto* slot = readableGuestBytes(
                        frame, list + index * sizeof(uint64_t), sizeof(uint64_t));
                    if (slot == nullptr) {
                        if (index == 0) {
                            setDarwinErrno(state, kDarwinEFAULT);
                            frame.generalPurpose[0] = 0;
                            return core::Status::ok();
                        }
                        break;
                    }
                    uint64_t pointer = 0;
                    std::memcpy(&pointer, slot, sizeof(pointer));
                    if (pointer == 0) break;
                    std::string root;
                    auto status = readGuestCString(frame, pointer, root,
                                                   "fts path list entry");
                    if (!status) return status;
                    roots.push_back(std::move(root));
                }
                if (roots.empty()) {
                    setDarwinErrno(state, kDarwinEINVAL);
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                Win32FtsStream stream;
                for (const auto& root : roots) {
                    buildFtsEntries(root, ftsBasename(root), 0, stream.entries);
                }
                std::lock_guard lock(state->mutex);
                const uint64_t token = state->nextFtsToken++;
                state->ftsStreams.emplace(token, std::move(stream));
                frame.generalPurpose[0] = token;
                return core::Status::ok();
            }
            if (symbol == "fts_read") {
                const uint64_t token = frame.generalPurpose[0];
                std::lock_guard lock(state->mutex);
                const auto found = state->ftsStreams.find(token);
                if (found == state->ftsStreams.end()) {
                    setDarwinErrno(state, kDarwinEBADF);
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                auto& stream = found->second;
                if (stream.next >= stream.entries.size()) {
                    setDarwinErrno(state, 0);
                    stream.hasLastReturned = false;
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const size_t index = stream.next;
                uint64_t address = 0;
                auto status = materializeFtsEntry(
                    frame, state, stream, stream.entries[index], address);
                if (!status) {
                    const auto materializedError = core::Status::error(
                        core::StatusCode::ResourceExhausted,
                        "fts_read could not allocate the entry buffer");
                    (void)materializedError;
                    setDarwinErrno(state, kDarwinENOMEM);
                    frame.generalPurpose[0] = 0;
                    return status;
                }
                stream.next = index + 1;
                stream.lastReturned = index;
                stream.hasLastReturned = true;
                setDarwinErrno(state, 0);
                frame.generalPurpose[0] = address;
                return core::Status::ok();
            }
            if (symbol == "fts_set") {
                const uint64_t token = frame.generalPurpose[0];
                const int instruction = static_cast<int>(frame.generalPurpose[2]);
                std::lock_guard lock(state->mutex);
                const auto found = state->ftsStreams.find(token);
                if (found == state->ftsStreams.end()) {
                    setDarwinErrno(state, kDarwinEBADF);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                auto& stream = found->second;
                if (instruction == 4 && stream.hasLastReturned) {  // FTS_SKIP
                    const auto& entry = stream.entries[stream.lastReturned];
                    if (entry.info == 1 && entry.hasPost &&
                        entry.postIndex > stream.lastReturned) {
                        stream.next = entry.postIndex;
                    }
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            // fts_close
            const uint64_t token = frame.generalPurpose[0];
            uint64_t block = 0;
            {
                std::lock_guard lock(state->mutex);
                const auto found = state->ftsStreams.find(token);
                if (found == state->ftsStreams.end()) {
                    setDarwinErrno(state, kDarwinEBADF);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                block = found->second.guestBlock;
                state->ftsStreams.erase(found);
            }
            if (block != 0) state->primitives.releaseGuestMemory(block);
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }, guestAddress);
}

core::Status bindDarwinRemovefile(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(identity));
    return bindWin32ProviderCall("libSystem", identity, bridge,
        [state, symbol](auto& frame) -> core::Status {
            if (symbol == "removefile_state_alloc") {
                std::lock_guard lock(state->mutex);
                const uint64_t token = state->nextRemovefileToken++;
                state->removefileStates.emplace(token, Win32RemovefileState{});
                frame.generalPurpose[0] = token;
                return core::Status::ok();
            }
            if (symbol == "removefile_state_free") {
                std::lock_guard lock(state->mutex);
                state->removefileStates.erase(frame.generalPurpose[0]);
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "removefile_state_get") {
                const uint64_t token = frame.generalPurpose[0];
                const uint32_t key = static_cast<uint32_t>(frame.generalPurpose[1]);
                const uint64_t destination = frame.generalPurpose[2];
                Win32RemovefileState snapshot;
                bool found = false;
                {
                    std::lock_guard lock(state->mutex);
                    const auto it = state->removefileStates.find(token);
                    if (it != state->removefileStates.end()) {
                        snapshot = it->second;
                        found = true;
                    }
                }
                if (!found) {
                    setDarwinErrno(state, kDarwinEINVAL);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                core::Status status = core::Status::ok();
                switch (key) {
                    case 1: status = writeGuestValue(frame, destination, &snapshot.confirmCallback, 8, "removefile_state_get"); break;
                    case 2: status = writeGuestValue(frame, destination, &snapshot.confirmContext, 8, "removefile_state_get"); break;
                    case 3: status = writeGuestValue(frame, destination, &snapshot.errorCallback, 8, "removefile_state_get"); break;
                    case 4: status = writeGuestValue(frame, destination, &snapshot.errorContext, 8, "removefile_state_get"); break;
                    case 5: status = writeGuestValue(frame, destination, &snapshot.error, 4, "removefile_state_get"); break;
                    case 6: status = writeGuestValue(frame, destination, &snapshot.statusCallback, 8, "removefile_state_get"); break;
                    case 7: status = writeGuestValue(frame, destination, &snapshot.statusContext, 8, "removefile_state_get"); break;
                    case 8: status = writeGuestValue(frame, destination, &snapshot.ftsent, 8, "removefile_state_get"); break;
                    default:
                        setDarwinErrno(state, kDarwinEINVAL);
                        frame.generalPurpose[0] = ~uint64_t{0};
                        return core::Status::ok();
                }
                if (!status) return status;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "removefile_state_set") {
                const uint64_t token = frame.generalPurpose[0];
                const uint32_t key = static_cast<uint32_t>(frame.generalPurpose[1]);
                const uint64_t value = frame.generalPurpose[2];
                std::lock_guard lock(state->mutex);
                const auto it = state->removefileStates.find(token);
                if (it == state->removefileStates.end()) {
                    setDarwinErrno(state, kDarwinEINVAL);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                auto& entry = it->second;
                switch (key) {
                    case 1: entry.confirmCallback = value; break;
                    case 2: entry.confirmContext = value; break;
                    case 3: entry.errorCallback = value; break;
                    case 4: entry.errorContext = value; break;
                    case 6: entry.statusCallback = value; break;
                    case 7: entry.statusContext = value; break;
                    default:
                        setDarwinErrno(state, kDarwinEINVAL);
                        frame.generalPurpose[0] = ~uint64_t{0};
                        return core::Status::ok();
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            // removefile
            const uint64_t token = frame.generalPurpose[1];
            const uint32_t flags = static_cast<uint32_t>(frame.generalPurpose[2]);
            std::string rootPath;
            auto status = readGuestCString(frame, frame.generalPurpose[0], rootPath,
                                           "removefile path");
            if (!status) return status;
            Win32RemovefileState operation;
            bool hasState = false;
            {
                std::lock_guard lock(state->mutex);
                const auto it = state->removefileStates.find(token);
                if (it != state->removefileStates.end()) {
                    operation = it->second;
                    hasState = true;
                }
            }
            auto recordError = [&](int32_t errorValue) {
                if (!hasState) return;
                std::lock_guard lock(state->mutex);
                const auto it = state->removefileStates.find(token);
                if (it != state->removefileStates.end()) it->second.error = errorValue;
            };
            auto invokeCallback = [&](uint64_t callback, uint64_t context,
                                      uint64_t guestPath, int32_t& result) -> core::Status {
                std::array<uint64_t, 8> arguments{};
                arguments[0] = token;
                arguments[1] = guestPath;
                arguments[2] = context;
                uint64_t raw = 0;
                auto callStatus = invokeWin32GuestFunctionArgs(
                    state, callback, arguments, 3, raw);
                result = static_cast<int32_t>(raw);
                return callStatus;
            };
            bool stopped = false;
            auto handleFailure = [&](const std::string&, uint64_t guestPath,
                                     int32_t errorValue, core::Status& outStatus) -> bool {
                recordError(errorValue);
                if (operation.errorCallback == 0) {
                    setDarwinErrno(state, errorValue);
                    return false;
                }
                int32_t decision = 0;
                outStatus = invokeCallback(operation.errorCallback,
                                           operation.errorContext, guestPath,
                                           decision);
                if (!outStatus) return false;
                if (decision == 0) return true;  // REMOVEFILE_PROCEED
                setDarwinErrno(state, errorValue);
                return false;
            };
            std::function<core::Status(const std::string&, uint64_t)> removeEntry;
            removeEntry = [&](const std::string& path,
                              uint64_t guestPath) -> core::Status {
                if (operation.confirmCallback != 0) {
                    int32_t decision = 0;
                    auto callStatus = invokeCallback(operation.confirmCallback,
                                                     operation.confirmContext,
                                                     guestPath, decision);
                    if (!callStatus) return callStatus;
                    if (decision == 1) return core::Status::ok();  // SKIP
                    if (decision == 2) {
                        stopped = true;
                        setDarwinErrno(state, 89);  // ECANCELED
                        recordError(89);
                        return core::Status::ok();
                    }
                }
                const DWORD attributes = GetFileAttributesA(path.c_str());
                if (attributes == INVALID_FILE_ATTRIBUTES) {
                    int32_t errorValue =
                        darwinErrnoFromWin32Error(GetLastError());
                    core::Status callStatus = core::Status::ok();
                    if (!handleFailure(path, guestPath, errorValue, callStatus))
                        return callStatus;
                    return core::Status::ok();
                }
                const bool reparse =
                    (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
                const bool directory =
                    (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                if (!directory || reparse) {
                    if ((attributes & FILE_ATTRIBUTE_READONLY) != 0) {
                        SetFileAttributesA(path.c_str(),
                                           attributes & ~FILE_ATTRIBUTE_READONLY);
                    }
                    const BOOL removed = directory
                        ? RemoveDirectoryA(path.c_str())
                        : DeleteFileA(path.c_str());
                    if (!removed) {
                        int32_t errorValue =
                            darwinErrnoFromWin32Error(GetLastError());
                        core::Status callStatus = core::Status::ok();
                        if (!handleFailure(path, guestPath, errorValue, callStatus))
                            return callStatus;
                    }
                    return core::Status::ok();
                }
                if ((flags & 1U) != 0) {  // REMOVEFILE_RECURSIVE
                    std::error_code error;
                    std::filesystem::directory_iterator iterator(path, error);
                    if (!error) {
                        std::vector<std::string> children;
                        const std::filesystem::directory_iterator end;
                        while (iterator != end) {
                            const auto nativeName =
                                iterator->path().filename().u8string();
                            children.emplace_back(nativeName.begin(),
                                                  nativeName.end());
                            iterator.increment(error);
                            if (error) break;
                        }
                        std::sort(children.begin(), children.end());
                        for (const auto& child : children) {
                            std::string childPath = path;
                            if (!childPath.empty() && childPath.back() != '/' &&
                                childPath.back() != '\\') {
                                childPath.push_back('/');
                            }
                            childPath += child;
                            const uint64_t childGuest =
                                state->primitives.allocateGuestMemory(childPath.size() + 1);
                            if (childGuest == 0) {
                                return core::Status::error(
                                    core::StatusCode::ResourceExhausted,
                                    "removefile could not allocate a child path");
                            }
                            std::memcpy(reinterpret_cast<void*>(childGuest),
                                        childPath.c_str(), childPath.size() + 1);
                            auto childStatus = removeEntry(childPath, childGuest);
                            state->primitives.releaseGuestMemory(childGuest);
                            if (!childStatus) return childStatus;
                            if (stopped) return core::Status::ok();
                        }
                    }
                }
                if (stopped) return core::Status::ok();
                if (!RemoveDirectoryA(path.c_str())) {
                    int32_t errorValue = darwinErrnoFromWin32Error(GetLastError());
                    core::Status callStatus = core::Status::ok();
                    if (!handleFailure(path, guestPath, errorValue, callStatus))
                        return callStatus;
                }
                return core::Status::ok();
            };
            status = removeEntry(rootPath, frame.generalPurpose[0]);
            if (!status) return status;
            if (stopped) {
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            setDarwinErrno(state, 0);
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }, guestAddress);
}

namespace {
int64_t daysFromCivil(int year, unsigned month, unsigned day) noexcept {
    year -= month <= 2 ? 1 : 0;
    const int era = (year >= 0 ? year : year - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(year - era * 400);
    const unsigned adjustedMonth = month > 2 ? month - 3 : month + 9;
    const unsigned doy = (153 * adjustedMonth + 2) / 5 + day - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return static_cast<int64_t>(era) * 146097 + static_cast<int64_t>(doe) - 719468;
}

uint64_t ensureTimeZoneNamesSlot(
    const std::shared_ptr<Win32LibSystemProviderState>& state) {
    std::lock_guard lock(state->mutex);
    if (state->timeZoneNamesSlot == 0) {
        const uint64_t slot = state->primitives.allocateGuestMemory(16);
        if (slot != 0) {
            std::memcpy(reinterpret_cast<void*>(slot), "UTC", 4);
            std::memcpy(reinterpret_cast<void*>(slot + 8), "local", 6);
            state->timeZoneNamesSlot = slot;
        }
    }
    return state->timeZoneNamesSlot;
}

core::Status writeDarwinTm(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t address,
    const struct tm& host, int64_t gmtoff, uint64_t zoneAddress) {
    uint8_t bytes[56] = {};
    writeLittle32(bytes, 0, static_cast<uint32_t>(host.tm_sec));
    writeLittle32(bytes, 4, static_cast<uint32_t>(host.tm_min));
    writeLittle32(bytes, 8, static_cast<uint32_t>(host.tm_hour));
    writeLittle32(bytes, 12, static_cast<uint32_t>(host.tm_mday));
    writeLittle32(bytes, 16, static_cast<uint32_t>(host.tm_mon));
    writeLittle32(bytes, 20, static_cast<uint32_t>(host.tm_year));
    writeLittle32(bytes, 24, static_cast<uint32_t>(host.tm_wday));
    writeLittle32(bytes, 28, static_cast<uint32_t>(host.tm_yday));
    writeLittle32(bytes, 32, static_cast<uint32_t>(host.tm_isdst));
    writeLittle64(bytes, 40, static_cast<uint64_t>(gmtoff));
    writeLittle64(bytes, 48, zoneAddress);
    return writeGuestValue(frame, address, bytes, sizeof(bytes), "tm result");
}

int64_t tmWallSeconds(const int32_t fields[9]) {
    const int64_t days = daysFromCivil(fields[5] + 1900,
                                       static_cast<unsigned>(fields[4] + 1),
                                       static_cast<unsigned>(fields[3]));
    return days * 86400 + fields[2] * 3600 + fields[1] * 60 + fields[0];
}

std::string formatStrftime(const std::string& format, const int32_t fields[9],
                           int64_t gmtoff, const std::string& zoneName) {
    static const char* kShortDays[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static const char* kLongDays[] = {"Sunday", "Monday", "Tuesday", "Wednesday",
                                      "Thursday", "Friday", "Saturday"};
    static const char* kShortMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                         "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    static const char* kLongMonths[] = {"January", "February", "March", "April",
                                        "May", "June", "July", "August",
                                        "September", "October", "November", "December"};
    auto two = [](int value) {
        char buffer[8];
        std::snprintf(buffer, sizeof(buffer), "%02d", value);
        return std::string(buffer);
    };
    auto pad3 = [](int value) {
        char buffer[8];
        std::snprintf(buffer, sizeof(buffer), "%03d", value);
        return std::string(buffer);
    };
    const int wday = ((fields[6] % 7) + 7) % 7;
    const int mon = ((fields[4] % 12) + 12) % 12;
    const int year = fields[5] + 1900;
    const int hour12 = fields[2] % 12 == 0 ? 12 : fields[2] % 12;
    std::string out;
    for (size_t index = 0; index < format.size(); ++index) {
        if (format[index] != '%' || index + 1 >= format.size()) {
            out.push_back(format[index]);
            continue;
        }
        const char spec = format[++index];
        switch (spec) {
            case '%': out.push_back('%'); break;
            case 'n': out.push_back('\n'); break;
            case 't': out.push_back('\t'); break;
            case 'Y': out += std::to_string(year); break;
            case 'y': out += two(((year % 100) + 100) % 100); break;
            case 'C': out += two(year / 100); break;
            case 'm': out += two(fields[4] + 1); break;
            case 'd': out += two(fields[3]); break;
            case 'e': {
                char buffer[8];
                std::snprintf(buffer, sizeof(buffer), "%2d", fields[3]);
                out += buffer;
                break;
            }
            case 'H': out += two(fields[2]); break;
            case 'I': out += two(hour12); break;
            case 'k': {
                char buffer[8];
                std::snprintf(buffer, sizeof(buffer), "%2d", fields[2]);
                out += buffer;
                break;
            }
            case 'l': {
                char buffer[8];
                std::snprintf(buffer, sizeof(buffer), "%2d", hour12);
                out += buffer;
                break;
            }
            case 'M': out += two(fields[1]); break;
            case 'S': out += two(fields[0]); break;
            case 'p': out += fields[2] < 12 ? "AM" : "PM"; break;
            case 'P': out += fields[2] < 12 ? "am" : "pm"; break;
            case 'a': out += kShortDays[wday]; break;
            case 'A': out += kLongDays[wday]; break;
            case 'b':
            case 'h': out += kShortMonths[mon]; break;
            case 'B': out += kLongMonths[mon]; break;
            case 'j': out += pad3(fields[7] + 1); break;
            case 'w': out += std::to_string(wday); break;
            case 'u': out += std::to_string(wday == 0 ? 7 : wday); break;
            case 'Z': out += zoneName; break;
            case 'z': {
                const char sign = gmtoff < 0 ? '-' : '+';
                const int64_t absolute = gmtoff < 0 ? -gmtoff : gmtoff;
                char buffer[16];
                std::snprintf(buffer, sizeof(buffer), "%c%02d%02d", sign,
                              static_cast<int>(absolute / 3600),
                              static_cast<int>((absolute % 3600) / 60));
                out += buffer;
                break;
            }
            case 'F': out += std::to_string(year) + "-" + two(fields[4] + 1) + "-" + two(fields[3]); break;
            case 'T': out += two(fields[2]) + ":" + two(fields[1]) + ":" + two(fields[0]); break;
            case 'R': out += two(fields[2]) + ":" + two(fields[1]); break;
            case 'D': out += two(fields[4] + 1) + "/" + two(fields[3]) + "/" + two(((year % 100) + 100) % 100); break;
            case 'c': {
                char buffer[64];
                std::snprintf(buffer, sizeof(buffer), "%s %s %2d %02d:%02d:%02d %d",
                              kShortDays[wday], kShortMonths[mon], fields[3],
                              fields[2], fields[1], fields[0], year);
                out += buffer;
                break;
            }
            default:
                out.push_back('%');
                out.push_back(spec);
                break;
        }
    }
    return out;
}
}  // namespace

core::Status bindDarwinSystemExtras(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(identity));
    return bindWin32ProviderCall("libSystem", identity, bridge,
        [state, symbol](auto& frame) -> core::Status {
            if (symbol == "geteuid" || symbol == "getegid") {
                frame.generalPurpose[0] =
                    symbol == "geteuid" ? kDarwinInteractiveUid
                                        : kDarwinInteractiveGid;
                return core::Status::ok();
            }
            if (symbol == "pthread_getugid_np") {
                const uint32_t uid = kDarwinInteractiveUid;
                const uint32_t gid = kDarwinInteractiveGid;
                auto status = writeGuestValue(frame, frame.generalPurpose[0], &uid,
                                              sizeof(uid), "pthread_getugid_np uid");
                if (!status) return status;
                status = writeGuestValue(frame, frame.generalPurpose[1], &gid,
                                         sizeof(gid), "pthread_getugid_np gid");
                if (!status) return status;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "getpwnam_r" || symbol == "getpwuid_r") {
                std::string requestedName;
                uint32_t requestedUid = kDarwinInteractiveUid;
                if (symbol == "getpwnam_r") {
                    auto status = readGuestCString(frame, frame.generalPurpose[0],
                                                   requestedName, "getpwnam_r name");
                    if (!status) return status;
                    bool valid = requestedName == "mobile" || requestedName == "root";
                    if (!valid) {
                        std::string userName;
                        if (lookupGuestEnvironment(state, "USER", userName) &&
                            userName == requestedName) valid = true;
                    }
                    if (!valid) {
                        const uint64_t resultSlot = frame.generalPurpose[4];
                        uint64_t zero = 0;
                        auto writeStatus = writeGuestValue(frame, resultSlot, &zero,
                                                           sizeof(zero),
                                                           "getpwnam_r result");
                        if (!writeStatus) return writeStatus;
                        frame.generalPurpose[0] = 0;
                        return core::Status::ok();
                    }
                    requestedUid = requestedName == "root" ? 0 : kDarwinInteractiveUid;
                } else {
                    requestedUid = static_cast<uint32_t>(frame.generalPurpose[0]);
                    if (requestedUid != 0 && requestedUid != kDarwinInteractiveUid) {
                        const uint64_t resultSlot = frame.generalPurpose[4];
                        uint64_t zero = 0;
                        auto writeStatus = writeGuestValue(frame, resultSlot, &zero,
                                                           sizeof(zero),
                                                           "getpwuid_r result");
                        if (!writeStatus) return writeStatus;
                        frame.generalPurpose[0] = 0;
                        return core::Status::ok();
                    }
                }
                const uint64_t structAddress = frame.generalPurpose[1];
                const uint64_t bufferAddress = frame.generalPurpose[2];
                const size_t bufferSize = static_cast<size_t>(frame.generalPurpose[3]);
                const uint64_t resultSlot = frame.generalPurpose[4];
                auto* structBytes = writableGuestBytes(frame, structAddress, 72);
                auto* bufferBytes = bufferSize == 0 ? nullptr
                    : writableGuestBytes(frame, bufferAddress, bufferSize);
                if (structBytes == nullptr || bufferBytes == nullptr) {
                    const uint32_t rangeError = kDarwinERANGE;
                    if (resultSlot != 0) {
                        uint64_t zero = 0;
                        (void)writeGuestValue(frame, resultSlot, &zero, sizeof(zero),
                                              "getpwuid_r result");
                    }
                    (void)rangeError;
                    frame.generalPurpose[0] = kDarwinERANGE;
                    return core::Status::ok();
                }
                std::string name = requestedUid == 0 ? "root" : "mobile";
                std::string passwd = "*";
                std::string gecos = requestedUid == 0 ? "System Administrator"
                                                      : "Mobile User";
                std::string home = guestHomeDirectory(state);
                std::string shell = "/bin/zsh";
                size_t cursor = 0;
                auto place = [&](const std::string& text, uint64_t& out) -> bool {
                    if (text.size() + 1 > bufferSize - cursor) return false;
                    std::memcpy(bufferBytes + cursor, text.c_str(), text.size() + 1);
                    out = bufferAddress + cursor;
                    cursor += text.size() + 1;
                    return true;
                };
                uint64_t namePtr = 0, passwdPtr = 0, classPtr = 0, gecosPtr = 0;
                uint64_t dirPtr = 0, shellPtr = 0;
                if (!place(name, namePtr) || !place(passwd, passwdPtr) ||
                    !place("", classPtr) || !place(gecos, gecosPtr) ||
                    !place(home, dirPtr) || !place(shell, shellPtr)) {
                    if (resultSlot != 0) {
                        uint64_t zero = 0;
                        (void)writeGuestValue(frame, resultSlot, &zero, sizeof(zero),
                                              "getpwuid_r result");
                    }
                    frame.generalPurpose[0] = kDarwinERANGE;
                    return core::Status::ok();
                }
                std::memset(structBytes, 0, 72);
                writeLittle64(structBytes, 0, namePtr);
                writeLittle64(structBytes, 8, passwdPtr);
                writeLittle32(structBytes, 16, requestedUid);
                writeLittle32(structBytes, 20, kDarwinInteractiveGid);
                writeLittle64(structBytes, 32, classPtr);
                writeLittle64(structBytes, 40, gecosPtr);
                writeLittle64(structBytes, 48, dirPtr);
                writeLittle64(structBytes, 56, shellPtr);
                auto status = writeGuestValue(frame, resultSlot, &structAddress,
                                              sizeof(structAddress),
                                              "getpwuid_r result");
                if (!status) return status;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "getgrnam_r" || symbol == "getgrgid_r") {
                bool valid = true;
                uint32_t requestedGid = kDarwinInteractiveGid;
                if (symbol == "getgrnam_r") {
                    std::string name;
                    auto status = readGuestCString(frame, frame.generalPurpose[0],
                                                   name, "getgrnam_r name");
                    if (!status) return status;
                    if (name == "staff") requestedGid = kDarwinInteractiveGid;
                    else if (name == "wheel") requestedGid = 0;
                    else if (name == "everyone") requestedGid = 12;
                    else valid = false;
                } else {
                    requestedGid = static_cast<uint32_t>(frame.generalPurpose[0]);
                    valid = requestedGid == 0 || requestedGid == 12 ||
                            requestedGid == kDarwinInteractiveGid;
                }
                const uint64_t resultSlot = frame.generalPurpose[4];
                if (!valid) {
                    uint64_t zero = 0;
                    auto status = writeGuestValue(frame, resultSlot, &zero, sizeof(zero),
                                                  "getgrgid_r result");
                    if (!status) return status;
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const uint64_t structAddress = frame.generalPurpose[1];
                const uint64_t bufferAddress = frame.generalPurpose[2];
                const size_t bufferSize = static_cast<size_t>(frame.generalPurpose[3]);
                auto* structBytes = writableGuestBytes(frame, structAddress, 32);
                auto* bufferBytes = bufferSize < 16 ? nullptr
                    : writableGuestBytes(frame, bufferAddress, bufferSize);
                if (structBytes == nullptr || bufferBytes == nullptr) {
                    if (resultSlot != 0) {
                        uint64_t zero = 0;
                        (void)writeGuestValue(frame, resultSlot, &zero, sizeof(zero),
                                              "getgrgid_r result");
                    }
                    frame.generalPurpose[0] = kDarwinERANGE;
                    return core::Status::ok();
                }
                const std::string groupName = requestedGid == 0 ? "wheel"
                    : requestedGid == 12 ? "everyone" : "staff";
                const size_t nameBytes = groupName.size() + 1;
                const size_t membersOffset = (nameBytes + 7U) & ~size_t{7U};
                if (membersOffset + 8 > bufferSize) {
                    if (resultSlot != 0) {
                        uint64_t zero = 0;
                        (void)writeGuestValue(frame, resultSlot, &zero, sizeof(zero),
                                              "getgrgid_r result");
                    }
                    frame.generalPurpose[0] = kDarwinERANGE;
                    return core::Status::ok();
                }
                std::memcpy(bufferBytes, groupName.c_str(), nameBytes);
                uint64_t nullMember = 0;
                std::memcpy(bufferBytes + membersOffset, &nullMember,
                            sizeof(nullMember));
                std::memset(structBytes, 0, 32);
                writeLittle64(structBytes, 0, bufferAddress);
                writeLittle64(structBytes, 8, bufferAddress + nameBytes);
                std::memcpy(bufferBytes + nameBytes, "*", 2);
                writeLittle32(structBytes, 16, requestedGid);
                writeLittle64(structBytes, 24, bufferAddress + membersOffset);
                auto status = writeGuestValue(frame, resultSlot, &structAddress,
                                              sizeof(structAddress),
                                              "getgrgid_r result");
                if (!status) return status;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "gettimeofday") {
                FILETIME fileTime{};
                GetSystemTimePreciseAsFileTime(&fileTime);
                ULARGE_INTEGER ticks{};
                ticks.LowPart = fileTime.dwLowDateTime;
                ticks.HighPart = fileTime.dwHighDateTime;
                const uint64_t unixTicks = ticks.QuadPart - 116444736000000000ULL;
                const int64_t seconds = static_cast<int64_t>(unixTicks / 10000000ULL);
                const int32_t micros = static_cast<int32_t>(
                    (unixTicks % 10000000ULL) / 10ULL);
                uint8_t timeval[16] = {};
                writeLittle64(timeval, 0, static_cast<uint64_t>(seconds));
                std::memcpy(timeval + 8, &micros, sizeof(micros));
                if (frame.generalPurpose[0] != 0) {
                    auto status = writeGuestValue(frame, frame.generalPurpose[0],
                                                  timeval, sizeof(timeval),
                                                  "gettimeofday timeval");
                    if (!status) return status;
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "mach_absolute_time") {
                frame.generalPurpose[0] = monotonicNanoseconds();
                return core::Status::ok();
            }
            if (symbol == "mach_timebase_info") {
                uint64_t info = (uint64_t{1}) | (uint64_t{1} << 32);
                auto status = writeGuestValue(frame, frame.generalPurpose[0], &info,
                                              sizeof(info), "mach_timebase_info");
                if (!status) return status;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "gmtime_r" || symbol == "localtime_r") {
                const auto* timeBytes = readableGuestBytes(frame, frame.generalPurpose[0],
                                                           sizeof(int64_t));
                if (timeBytes == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "gmtime_r/localtime_r time is unreadable");
                }
                int64_t seconds = 0;
                std::memcpy(&seconds, timeBytes, sizeof(seconds));
                __time64_t hostTime = static_cast<__time64_t>(seconds);
                struct tm host{};
                const bool local = symbol == "localtime_r";
                const errno_t conversion = local
                    ? _localtime64_s(&host, &hostTime)
                    : _gmtime64_s(&host, &hostTime);
                if (conversion != 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                int64_t gmtoff = 0;
                if (local) {
                    const int32_t localFields[9] = {
                        host.tm_sec, host.tm_min, host.tm_hour, host.tm_mday,
                        host.tm_mon, host.tm_year, host.tm_wday, host.tm_yday,
                        host.tm_isdst};
                    gmtoff = tmWallSeconds(localFields) - seconds;
                }
                const uint64_t zoneSlot = ensureTimeZoneNamesSlot(state);
                const uint64_t zoneAddress = zoneSlot == 0 ? 0
                    : (local ? zoneSlot + 8 : zoneSlot);
                frame.generalPurpose[0] = frame.generalPurpose[1];
                return writeDarwinTm(frame, frame.generalPurpose[1], host, gmtoff,
                                     zoneAddress);
            }
            if (symbol == "strftime") {
                const uint64_t destination = frame.generalPurpose[0];
                const size_t maxSize = static_cast<size_t>(frame.generalPurpose[1]);
                std::string format;
                auto status = readGuestCString(frame, frame.generalPurpose[2], format,
                                               "strftime format");
                if (!status) return status;
                const auto* timeBytes = readableGuestBytes(frame, frame.generalPurpose[3], 56);
                if (timeBytes == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "strftime tm is unreadable");
                }
                int32_t fields[9] = {};
                for (size_t index = 0; index < 9; ++index) {
                    std::memcpy(&fields[index], timeBytes + index * 4, 4);
                }
                int64_t gmtoff = 0;
                std::memcpy(&gmtoff, timeBytes + 40, sizeof(gmtoff));
                uint64_t zonePointer = 0;
                std::memcpy(&zonePointer, timeBytes + 48, sizeof(zonePointer));
                std::string zoneName = "UTC";
                if (zonePointer != 0) {
                    (void)readGuestCString(frame, zonePointer, zoneName, "strftime zone");
                }
                const std::string formatted =
                    formatStrftime(format, fields, gmtoff, zoneName);
                if (maxSize == 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                if (formatted.size() + 1 > maxSize) {
                    if (destination != 0) {
                        auto* out = writableGuestBytes(frame, destination, 1);
                        if (out != nullptr) out[0] = 0;
                    }
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                auto* out = writableGuestBytes(frame, destination, formatted.size() + 1);
                if (out == nullptr) return invalidGuestMemory("strftime");
                std::memcpy(out, formatted.c_str(), formatted.size() + 1);
                frame.generalPurpose[0] = formatted.size();
                return core::Status::ok();
            }
            if (symbol == "uname") {
                auto* out = writableGuestBytes(frame, frame.generalPurpose[0], 1280);
                if (out == nullptr) return invalidGuestMemory("uname");
                std::memset(out, 0, 1280);
                std::memcpy(out + 0, "Darwin", 7);
                std::memcpy(out + 256, "localhost", 10);
                std::memcpy(out + 512, "25.0.0", 7);
                std::memcpy(out + 768, "Darwin Kernel Version 25.0.0", 29);
                std::memcpy(out + 1024, "arm64", 6);
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "gethostname") {
                const uint64_t buffer = frame.generalPurpose[0];
                const size_t length = static_cast<size_t>(frame.generalPurpose[1]);
                if (buffer == 0 || length == 0) {
                    setDarwinErrno(state, kDarwinEINVAL);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                auto* out = writableGuestBytes(frame, buffer, length);
                if (out == nullptr) return invalidGuestMemory("gethostname");
                const std::string hostname = "localhost";
                const size_t copy = (std::min)(hostname.size(), length - 1);
                std::memcpy(out, hostname.data(), copy);
                out[copy] = 0;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "sysconf") {
                const int name = static_cast<int>(frame.generalPurpose[0]);
                int64_t value = -1;
                switch (name) {
                    case 1: value = 1048576; break;      // _SC_ARG_MAX
                    case 3: value = 100; break;          // _SC_CLK_TCK
                    case 5: value = 256; break;          // _SC_OPEN_MAX
                    case 29: value = 16384; break;       // _SC_PAGESIZE
                    case 57:
                    case 58: value = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS); break;
                    case 70:
                    case 71: value = 4096; break;        // GETGR/PW_R_SIZE_MAX
                    case 200: value = static_cast<int64_t>(physicalMemoryBytes() / 16384); break;
                    default:
                        setDarwinErrno(state, kDarwinEINVAL);
                        break;
                }
                frame.generalPurpose[0] = static_cast<uint64_t>(value);
                return core::Status::ok();
            }
            if (symbol == "sysctl" || symbol == "sysctlbyname") {
                const auto valueForInt = [&](int32_t& out) -> bool {
                    out = static_cast<int32_t>(GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
                    return true;
                };
                const bool byName = symbol == "sysctlbyname";
                std::string name;
                int selector = 0;
                int subselector = 0;
                if (byName) {
                    auto status = readGuestCString(frame, frame.generalPurpose[0], name,
                                                   "sysctlbyname name");
                    if (!status) return status;
                    selector = -1;
                } else {
                    const auto* mib = readableGuestBytes(frame, frame.generalPurpose[0],
                                                         8);
                    if (mib == nullptr) {
                        setDarwinErrno(state, kDarwinEFAULT);
                        frame.generalPurpose[0] = ~uint64_t{0};
                        return core::Status::ok();
                    }
                    int32_t first = 0, second = 0;
                    std::memcpy(&first, mib, 4);
                    std::memcpy(&second, mib + 4, 4);
                    selector = first;
                    subselector = second;
                }
                std::vector<uint8_t> payload;
                auto putInt32 = [&](int32_t value) {
                    payload.resize(4);
                    std::memcpy(payload.data(), &value, 4);
                };
                auto putUInt64 = [&](uint64_t value) {
                    payload.resize(8);
                    std::memcpy(payload.data(), &value, 8);
                };
                auto putString = [&](const std::string& value) {
                    payload.assign(value.begin(), value.end());
                    payload.push_back(0);
                };
                bool recognized = true;
                if (byName) {
                    if (name == "hw.ncpu" || name == "hw.logicalcpu" ||
                        name == "hw.logicalcpu_max" || name == "hw.physicalcpu" ||
                        name == "hw.physicalcpu_max" || name == "hw.availablecpu") {
                        int32_t count = 0;
                        valueForInt(count);
                        putInt32(count);
                    } else if (name == "hw.memsize" || name == "hw.physmem") {
                        putUInt64(physicalMemoryBytes());
                    } else if (name == "hw.pagesize") {
                        putInt32(16384);
                    } else if (name == "hw.machine" || name == "hw.machinearch" ||
                               name == "hw.model" || name == "hw.targettype") {
                        putString(name == "hw.machine" || name == "hw.machinearch"
                                      ? "arm64" : "iPad");
                    } else if (name == "kern.ostype") {
                        putString("Darwin");
                    } else if (name == "kern.osproductversion") {
                        putString("26.0");
                    } else if (name == "kern.hostname") {
                        putString("localhost");
                    } else {
                        recognized = false;
                    }
                } else if (selector == 6) {  // CTL_HW
                    switch (subselector) {
                        case 1: putString("arm64"); break;    // HW_MACHINE
                        case 2: putString("iPad"); break;     // HW_MODEL
                        case 3:
                        case 25: {
                            int32_t count = 0;
                            valueForInt(count);
                            putInt32(count);
                            break;
                        }
                        case 7: putInt32(16384); break;       // HW_PAGESIZE
                        case 12: putString("arm64"); break;   // HW_MACHINE_ARCH
                        case 24: putUInt64(physicalMemoryBytes()); break;
                        default: recognized = false; break;
                    }
                } else {
                    recognized = false;
                }
                if (!recognized) {
                    setDarwinErrno(state, kDarwinENOTSUP);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                const uint64_t oldPointer = byName ? frame.generalPurpose[1]
                                                   : frame.generalPurpose[2];
                const uint64_t oldLengthPointer = byName ? frame.generalPurpose[2]
                                                         : frame.generalPurpose[3];
                if (oldLengthPointer != 0) {
                    const auto* lengthBytes = readableGuestBytes(
                        frame, oldLengthPointer, sizeof(uint64_t));
                    if (lengthBytes == nullptr) return invalidGuestMemory(symbol);
                    size_t available = 0;
                    std::memcpy(&available, lengthBytes, sizeof(available));
                    if (oldPointer == 0) {
                        const uint64_t required = payload.size();
                        auto status = writeGuestValue(frame, oldLengthPointer,
                                                      &required, sizeof(required),
                                                      "sysctl oldlen");
                        if (!status) return status;
                        frame.generalPurpose[0] = 0;
                        return core::Status::ok();
                    }
                    if (available < payload.size()) {
                        const uint64_t required = payload.size();
                        auto status = writeGuestValue(frame, oldLengthPointer,
                                                      &required, sizeof(required),
                                                      "sysctl oldlen");
                        if (!status) return status;
                        setDarwinErrno(state, kDarwinENOMEM);
                        frame.generalPurpose[0] = ~uint64_t{0};
                        return core::Status::ok();
                    }
                    auto status = writeGuestValue(frame, oldPointer, payload.data(),
                                                  payload.size(), "sysctl oldp");
                    if (!status) return status;
                    const uint64_t copied = payload.size();
                    status = writeGuestValue(frame, oldLengthPointer, &copied,
                                             sizeof(copied), "sysctl oldlen");
                    if (!status) return status;
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "vm_copy") {
                const uint64_t source = frame.generalPurpose[1];
                const size_t length = static_cast<size_t>(frame.generalPurpose[2]);
                const uint64_t destination = frame.generalPurpose[3];
                if (length == 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const auto* input = readableGuestBytes(frame, source, length);
                auto* output = writableGuestBytes(frame, destination, length);
                if (input == nullptr || output == nullptr) {
                    frame.generalPurpose[0] = 1;  // KERN_INVALID_ADDRESS
                    return core::Status::ok();
                }
                std::memmove(output, input, length);
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "_NSGetEnviron") {
                frame.generalPurpose[0] =
                    reinterpret_cast<uint64_t>(&state->environValue);
                return core::Status::ok();
            }
            if (symbol == "_NSGetExecutablePath") {
                const char* programName = state->programNameValue;
                std::string executablePath =
                    programName != nullptr && programName[0] != '\0'
                        ? darwinSlashes(programName) : std::string("Xcode");
                const size_t required = executablePath.size() + 1;
                const uint64_t sizePointer = frame.generalPurpose[1];
                if (sizePointer != 0) {
                    const auto* sizeBytes = readableGuestBytes(
                        frame, sizePointer, sizeof(uint32_t));
                    if (sizeBytes == nullptr) return invalidGuestMemory("_NSGetExecutablePath");
                    uint32_t capacity = 0;
                    std::memcpy(&capacity, sizeBytes, sizeof(capacity));
                    const uint64_t buffer = frame.generalPurpose[0];
                    if (buffer == 0 || capacity < required) {
                        const uint32_t needed = static_cast<uint32_t>(required);
                        auto status = writeGuestValue(frame, sizePointer, &needed,
                                                      sizeof(needed),
                                                      "_NSGetExecutablePath size");
                        if (!status) return status;
                        frame.generalPurpose[0] = ~uint64_t{0};
                        return core::Status::ok();
                    }
                    auto status = writeGuestValue(frame, buffer, executablePath.c_str(),
                                                  required, "_NSGetExecutablePath buffer");
                    if (!status) return status;
                    const uint32_t used = static_cast<uint32_t>(required);
                    status = writeGuestValue(frame, sizePointer, &used, sizeof(used),
                                             "_NSGetExecutablePath size");
                    if (!status) return status;
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol == "NXGetLocalArchInfo") {
                uint64_t slot = 0;
                {
                    std::lock_guard lock(state->mutex);
                    if (state->localArchInfoSlot == 0) {
                        const uint64_t allocated =
                            state->primitives.allocateGuestMemory(48);
                        if (allocated != 0) {
                            auto* bytes = reinterpret_cast<uint8_t*>(allocated);
                            std::memset(bytes, 0, 48);
                            std::memcpy(bytes + 32, "arm64", 6);
                            std::memcpy(bytes + 40, "ARM64", 6);
                            writeLittle64(bytes, 0, allocated + 32);   // name
                            writeLittle32(bytes, 8, 0x0100000CU);      // CPU_TYPE_ARM64
                            writeLittle32(bytes, 12, 0);               // CPU_SUBTYPE_ARM64_ALL
                            writeLittle32(bytes, 16, 1);               // NX_LittleEndian
                            writeLittle64(bytes, 24, allocated + 40);  // description
                            state->localArchInfoSlot = allocated;
                        }
                    }
                    slot = state->localArchInfoSlot;
                }
                frame.generalPurpose[0] = slot;
                return core::Status::ok();
            }
            if (symbol == "_dyld_image_count") {
                Win32GuestDynamicLoader loader;
                auto status = state->dynamicLinker.snapshot(loader);
                if (!status) return status;
                frame.generalPurpose[0] = loader.imageCount
                    ? static_cast<uint64_t>(loader.imageCount()) : 0;
                return core::Status::ok();
            }
            if (symbol == "_dyld_get_image_header") {
                Win32GuestDynamicLoader loader;
                auto status = state->dynamicLinker.snapshot(loader);
                if (!status) return status;
                const size_t index = static_cast<size_t>(frame.generalPurpose[0]);
                frame.generalPurpose[0] =
                    loader.imageHeader ? loader.imageHeader(index) : 0;
                return core::Status::ok();
            }
            if (symbol == "_dyld_get_image_name") {
                Win32GuestDynamicLoader loader;
                auto status = state->dynamicLinker.snapshot(loader);
                if (!status) return status;
                const size_t index = static_cast<size_t>(frame.generalPurpose[0]);
                std::string path;
                if (!loader.imagePath || !loader.imagePath(index, path)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                uint64_t address = 0;
                status = state->returnArena.store(path, address);
                if (!status) return status;
                frame.generalPurpose[0] = address;
                return core::Status::ok();
            }
            if (symbol == "_dyld_get_dlopen_image_header") {
                Win32GuestDynamicLoader loader;
                auto status = state->dynamicLinker.snapshot(loader);
                if (!status) return status;
                frame.generalPurpose[0] = loader.imageHeaderForHandle
                    ? loader.imageHeaderForHandle(frame.generalPurpose[0]) : 0;
                return core::Status::ok();
            }
            if (symbol == "dyld_program_sdk_at_least") {
                // The guest runs on a Darwin 26 runtime; every SDK version the
                // guest itself was linked against is available.
                frame.generalPurpose[0] = 1;
                return core::Status::ok();
            }
            if (symbol == "dlopen_preflight") {
                std::string path;
                auto status = readGuestCString(frame, frame.generalPurpose[0], path,
                                               "dlopen_preflight path");
                if (!status) return status;
                frame.generalPurpose[0] =
                    GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES ? 1 : 0;
                return core::Status::ok();
            }
            if (symbol == "raise") {
                const int signalNumber = static_cast<int>(frame.generalPurpose[0]);
                uint64_t handler = 0;
                {
                    std::lock_guard lock(state->mutex);
                    const auto found = state->signalHandlers.find(signalNumber);
                    if (found != state->signalHandlers.end()) handler = found->second;
                }
                if (handler > 1) {
                    uint64_t ignored = 0;
                    return invokeWin32GuestFunction(state, handler,
                        static_cast<uint64_t>(signalNumber), ignored);
                }
                return core::Status::error(core::StatusCode::Unsupported,
                    "guest raised signal " + std::to_string(signalNumber));
            }
            if (symbol == "macho_best_slice" || symbol == "macho_for_each_slice") {
                const bool forEach = symbol == "macho_for_each_slice";
                std::string path;
                auto status = readGuestCString(frame, frame.generalPurpose[0], path,
                                               "macho slice path");
                if (!status) return status;
                const uint64_t block = frame.generalPurpose[1];
                std::FILE* file = std::fopen(path.c_str(), "rb");
                if (file == nullptr) {
                    frame.generalPurpose[0] = kDarwinENOENT;
                    return core::Status::ok();
                }
                uint8_t magicBytes[4] = {};
                if (std::fread(magicBytes, 1, 4, file) != 4) {
                    std::fclose(file);
                    frame.generalPurpose[0] = 8;  // ENOEXEC
                    return core::Status::ok();
                }
                std::fseek(file, 0, SEEK_END);
                const long fileLength = std::ftell(file);
                const uint64_t totalSize = fileLength > 0
                    ? static_cast<uint64_t>(fileLength) : 0;
                std::fseek(file, 0, SEEK_SET);
                const auto readLE32 = [](const uint8_t* p) {
                    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) |
                           (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
                };
                const auto readBE32 = [](const uint8_t* p) {
                    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) |
                           (uint32_t(p[2]) << 8) | uint32_t(p[3]);
                };
                const uint32_t leMagic = readLE32(magicBytes);
                struct SliceInfo {
                    uint64_t offset;
                    uint64_t size;
                    uint32_t cputype;
                    uint8_t header[32];
                };
                std::vector<SliceInfo> slices;
                const bool thin64 = leMagic == 0xfeedfacfU;
                const bool thin32 = leMagic == 0xfeedfaceU;
                const bool fat32 = readBE32(magicBytes) == 0xcafebabeU;
                const bool fat64 = readBE32(magicBytes) == 0xcafebabfU;
                if (thin64 || thin32) {
                    SliceInfo slice{};
                    slice.offset = 0;
                    slice.size = totalSize;
                    std::fread(slice.header, 1, thin64 ? 32 : 28, file);
                    slice.cputype = readLE32(slice.header + 4);
                    slices.push_back(slice);
                } else if (fat32 || fat64) {
                    uint8_t countBytes[4] = {};
                    std::fread(countBytes, 1, 4, file);
                    const uint32_t count = readBE32(countBytes);
                    if (count == 0 || count > 64) {
                        std::fclose(file);
                        frame.generalPurpose[0] = 8;
                        return core::Status::ok();
                    }
                    std::vector<uint8_t> archTable(
                        static_cast<size_t>(count) * (fat64 ? 32 : 20));
                    if (std::fread(archTable.data(), 1, archTable.size(), file) !=
                        archTable.size()) {
                        std::fclose(file);
                        frame.generalPurpose[0] = 8;
                        return core::Status::ok();
                    }
                    for (uint32_t index = 0; index < count; ++index) {
                        const uint8_t* entry =
                            archTable.data() + index * (fat64 ? 32 : 20);
                        SliceInfo slice{};
                        slice.cputype = readBE32(entry);
                        if (fat64) {
                            const uint64_t high = readBE32(entry + 8);
                            const uint64_t low = readBE32(entry + 12);
                            slice.offset = (high << 32) | low;
                            const uint64_t sizeHigh = readBE32(entry + 16);
                            const uint64_t sizeLow = readBE32(entry + 20);
                            slice.size = (sizeHigh << 32) | sizeLow;
                        } else {
                            slice.offset = readBE32(entry + 8);
                            slice.size = readBE32(entry + 12);
                        }
                        _fseeki64(file, static_cast<__int64>(slice.offset), SEEK_SET);
                        std::fread(slice.header, 1, sizeof(slice.header), file);
                        slices.push_back(slice);
                    }
                } else {
                    std::fclose(file);
                    frame.generalPurpose[0] = 8;  // ENOEXEC
                    return core::Status::ok();
                }
                std::fclose(file);
                const bool wantsArm64Only = !forEach;
                uint32_t invoked = 0;
                bool foundArm64 = false;
                for (const auto& slice : slices) {
                    if (wantsArm64Only && slice.cputype != 0x0100000CU) continue;
                    foundArm64 = true;
                    if (block == 0) {
                        ++invoked;
                        if (!forEach) break;
                        continue;
                    }
                    const uint64_t invoke = blockInvokePointer(frame, block);
                    if (invoke == 0) break;
                    const uint64_t guestBlock =
                        state->primitives.allocateGuestMemory(48);
                    if (guestBlock == 0) {
                        return core::Status::error(core::StatusCode::ResourceExhausted,
                                                   "macho slice block buffer allocation failed");
                    }
                    auto* bytes = reinterpret_cast<uint8_t*>(guestBlock);
                    std::memset(bytes, 0, 48);
                    std::memcpy(bytes, slice.header, sizeof(slice.header));
                    std::array<uint64_t, 8> arguments{};
                    arguments[0] = block;
                    arguments[1] = guestBlock;
                    arguments[2] = slice.offset;
                    arguments[3] = slice.size;
                    arguments[4] = guestBlock + 32;
                    uint64_t ignored = 0;
                    status = invokeWin32GuestFunctionArgs(
                        state, invoke, arguments, forEach ? 5 : 4, ignored);
                    const bool stop = forEach && bytes[32] != 0;
                    state->primitives.releaseGuestMemory(guestBlock);
                    if (!status) return status;
                    ++invoked;
                    if (stop || !forEach) break;
                }
                frame.generalPurpose[0] = (wantsArm64Only && !foundArm64)
                    ? 86  // EBADARCH
                    : 0;
                return core::Status::ok();
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }, guestAddress);
}

core::Status bindDarwinOsExtras(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(identity));
    return bindWin32ProviderCall("libSystem", identity, bridge,
        [state, symbol](auto& frame) -> core::Status {
            if (symbol == "os_workgroup_parallel_create" ||
                symbol == "os_workgroup_create_with_workgroup" ||
                symbol == "os_workgroup_create_with_port") {
                frame.generalPurpose[0] = allocateDispatchToken(state);
                return core::Status::ok();
            }
            if (symbol == "os_workgroup_copy_port") {
                const uint64_t output = frame.generalPurpose[1];
                if (output != 0) {
                    const uint32_t zero = 0;
                    (void)writeGuestValue(frame, output, &zero, sizeof(zero),
                                          "os_workgroup_copy_port");
                }
                setDarwinErrno(state, kDarwinENOTSUP);
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol == "os_workgroup_join") {
                const uint64_t tokenOut = frame.generalPurpose[1];
                if (tokenOut != 0) {
                    auto* bytes = writableGuestBytes(frame, tokenOut, 40);
                    if (bytes == nullptr) {
                        return core::Status::error(
                            core::StatusCode::InvalidFormat,
                            "os_workgroup join token is not writable");
                    }
                    std::memset(bytes, 0, 40);
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "os_workgroup_leave") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "os_workgroup_cancel") {
                std::lock_guard lock(state->mutex);
                state->cancelledWorkgroups.insert(frame.generalPurpose[0]);
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "os_workgroup_testcancel") {
                std::lock_guard lock(state->mutex);
                frame.generalPurpose[0] =
                    state->cancelledWorkgroups.contains(frame.generalPurpose[0])
                        ? 1U : 0U;
                return core::Status::ok();
            }
            if (symbol == "os_workgroup_max_parallel_threads") {
                frame.generalPurpose[0] =
                    GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
                return core::Status::ok();
            }
            if (symbol == "os_workgroup_set_working_arena") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "os_workgroup_get_working_arena") {
                const uint64_t indexOut = frame.generalPurpose[1];
                if (indexOut != 0) {
                    const uint32_t zero = 0;
                    auto status = writeGuestValue(frame, indexOut, &zero,
                                                  sizeof(zero),
                                                  "os_workgroup_get_working_arena");
                    if (!status) return status;
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "os_workgroup_interval_start" ||
                symbol == "os_workgroup_interval_update" ||
                symbol == "os_workgroup_interval_finish") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "os_metric_group_create" ||
                symbol == "os_metric_dimensions_create" ||
                symbol == "_os_metric_int64_create_impl" ||
                symbol == "_os_metric_uint64_create_impl" ||
                symbol == "_os_metric_double_create_impl") {
                frame.generalPurpose[0] = allocateDispatchToken(state);
                return core::Status::ok();
            }
            if (symbol == "os_metric_dimensions_add" ||
                symbol == "_os_metric_int64_op_impl" ||
                symbol == "_os_metric_uint64_op_impl" ||
                symbol == "_os_metric_double_op_impl" ||
                symbol == "_os_metric_set_scale_impl" ||
                symbol == "_os_metric_set_unit_impl" ||
                symbol == "_os_signpost_pack_fill" ||
                symbol == "_os_signpost_pack_send") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }, guestAddress);
}

core::Status bindWin32LibSystemProviderSymbol(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t& guestAddress,
    bool& handled) {
    handled = true;
    if (!state) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "libSystem provider state is null");
    }
    const auto symbol = bareSymbol(symbolName);
    if (!state->primitivesStatus) return state->primitivesStatus;
    {
        bool primitiveHandled = false;
        auto primitiveStatus = state->primitives.bind(
            symbolName, bridge, guestAddress, primitiveHandled);
        if (!primitiveStatus) return primitiveStatus;
        if (primitiveHandled) return core::Status::ok();
    }
    if (symbol == "vm_page_size") {
        guestAddress = reinterpret_cast<uint64_t>(&state->vmPageSizeValue);
        return core::Status::ok();
    }
    if (symbol == "OBJC_CLASS_$_OS_os_log" ||
        symbol == "OBJC_METACLASS_$_OS_os_log" ||
        symbol == "OBJC_CLASS_$_OS_os_workgroup" ||
        symbol == "OBJC_METACLASS_$_OS_os_workgroup") {
        const std::string className =
            symbol.find("OS_os_log") != std::string_view::npos
                ? "OS_os_log" : "OS_os_workgroup";
        void* cls = nullptr;
        const auto status =
            objc::ensureWindowsHostClass(className, "NSObject", cls);
        if (!status) return status;
        if (symbol.starts_with("OBJC_METACLASS_"))
            cls = objc::nativeMetaClass(className);
        guestAddress = reinterpret_cast<uint64_t>(cls);
        return core::Status::ok();
    }
    {
        static constexpr std::string_view kLibcExtras[] = {
            "atoi", "atol", "strtod", "strtod_l", "strtof_l", "strtoul",
            "strncasecmp_l", "qsort", "bsearch", "memset_pattern16",
            "malloc_type_malloc", "malloc_type_calloc", "malloc_type_realloc",
            "wcslen", "mbstowcs", "wcstombs", "feof", "fileno", "fgets",
            "sprintf", "vdprintf",
        };
        for (const auto candidate : kLibcExtras) {
            if (symbol == candidate) {
                return bindDarwinLibcExtras(symbolName, bridge, state, guestAddress);
            }
        }
        static constexpr std::string_view kFileExtras[] = {
            "access", "chdir", "getcwd", "mkdir", "rmdir", "mktemp", "rename",
            "renameat", "unlinkat", "link", "symlink", "readlink", "fchmod",
            "chown", "chflags", "fsync", "openat", "fstatat", "utimes",
            "fcntl", "ioctl", "sem_open", "posix_madvise", "quotactl",
            "sysdir_start_search_path_enumeration",
            "sysdir_get_next_search_path_enumeration",
            "getxattr", "fgetxattr", "setxattr", "fsetxattr", "listxattr",
            "statfs", "getattrlist", "copyfile", "fcopyfile",
        };
        for (const auto candidate : kFileExtras) {
            if (symbol == candidate) {
                return bindDarwinFileExtras(symbolName, bridge, state, guestAddress);
            }
        }
        static constexpr std::string_view kFtsSymbols[] = {
            "fts_open", "fts_read", "fts_set", "fts_close",
        };
        for (const auto candidate : kFtsSymbols) {
            if (symbol == candidate) {
                return bindDarwinFts(symbolName, bridge, state, guestAddress);
            }
        }
        static constexpr std::string_view kRemovefileSymbols[] = {
            "removefile", "removefile_state_alloc", "removefile_state_free",
            "removefile_state_get", "removefile_state_set",
        };
        for (const auto candidate : kRemovefileSymbols) {
            if (symbol == candidate) {
                return bindDarwinRemovefile(symbolName, bridge, state, guestAddress);
            }
        }
        static constexpr std::string_view kSystemExtras[] = {
            "geteuid", "getegid", "pthread_getugid_np", "getpwnam_r",
            "getpwuid_r", "getgrnam_r", "getgrgid_r", "gettimeofday",
            "mach_absolute_time", "mach_timebase_info", "gmtime_r",
            "localtime_r", "strftime", "uname", "gethostname", "sysconf",
            "sysctl", "sysctlbyname", "vm_copy", "_NSGetEnviron",
            "_NSGetExecutablePath", "NXGetLocalArchInfo", "_dyld_image_count",
            "_dyld_get_image_header", "_dyld_get_image_name",
            "_dyld_get_dlopen_image_header", "dyld_program_sdk_at_least",
            "dlopen_preflight", "raise", "macho_best_slice",
            "macho_for_each_slice",
        };
        for (const auto candidate : kSystemExtras) {
            if (symbol == candidate) {
                return bindDarwinSystemExtras(symbolName, bridge, state, guestAddress);
            }
        }
        static constexpr std::string_view kOsExtras[] = {
            "os_workgroup_cancel", "os_workgroup_copy_port",
            "os_workgroup_create_with_port",
            "os_workgroup_create_with_workgroup",
            "os_workgroup_get_working_arena", "os_workgroup_interval_finish",
            "os_workgroup_interval_start", "os_workgroup_interval_update",
            "os_workgroup_join", "os_workgroup_leave",
            "os_workgroup_max_parallel_threads", "os_workgroup_parallel_create",
            "os_workgroup_set_working_arena", "os_workgroup_testcancel",
            "os_metric_group_create", "os_metric_dimensions_create",
            "os_metric_dimensions_add", "_os_metric_int64_create_impl",
            "_os_metric_int64_op_impl", "_os_metric_uint64_create_impl",
            "_os_metric_uint64_op_impl", "_os_metric_double_create_impl",
            "_os_metric_double_op_impl", "_os_metric_set_scale_impl",
            "_os_metric_set_unit_impl", "_os_signpost_pack_fill",
            "_os_signpost_pack_send",
        };
        for (const auto candidate : kOsExtras) {
            if (symbol == candidate) {
                return bindDarwinOsExtras(symbolName, bridge, state, guestAddress);
            }
        }
    }
    if (symbol == "__mb_cur_max") {
        guestAddress = reinterpret_cast<uint64_t>(&state->mbCurMax);
        return core::Status::ok();
    }
    if (symbol == "mach_task_self_") {
        guestAddress = reinterpret_cast<uint64_t>(&state->machTaskSelf);
        return core::Status::ok();
    }
    if (symbol == "_dispatch_main_q") {
        guestAddress = reinterpret_cast<uint64_t>(state->dispatchMainQueue.data());
        return core::Status::ok();
    }
    if (symbol == "_os_log_default") {
        state->defaultLogSlot = state->defaultLogToken;
        guestAddress = reinterpret_cast<uint64_t>(&state->defaultLogSlot);
        return core::Status::ok();
    }
    if (symbol == "_xpc_error_key_description") {
        guestAddress = reinterpret_cast<uint64_t>(&state->xpcErrorDescriptionSlot);
        return core::Status::ok();
    }
    if (symbol == "_xpc_type_error") {
        guestAddress = reinterpret_cast<uint64_t>(state->xpcErrorType.data());
        return core::Status::ok();
    }
    if (symbol == "OBJC_CLASS_$_OS_dispatch_queue" ||
        symbol == "OBJC_METACLASS_$_OS_dispatch_queue") {
        void* cls = nullptr;
        const auto status = objc::ensureWindowsHostClass(
            "OS_dispatch_queue", "NSObject", cls);
        if (!status) return status;
        if (symbol == "OBJC_METACLASS_$_OS_dispatch_queue") {
            cls = objc::nativeMetaClass("OS_dispatch_queue");
        }
        guestAddress = reinterpret_cast<uint64_t>(cls);
        return core::Status::ok();
    }
    if (symbol.starts_with("dispatch_")) {
        return bindDispatch(symbolName, bridge, state, guestAddress);
    }
    if (symbol.starts_with("os_log_") || symbol.starts_with("_os_log_") ||
        symbol.starts_with("os_variant_") || symbol.starts_with("_os_variant_")) {
        return bindOsLog(symbolName, bridge, state, guestAddress);
    }
    if (symbol.starts_with("xpc_")) {
        return bindXpc(symbolName, bridge, state, guestAddress);
    }
    if (symbol == "_Block_copy" || symbol == "_Block_release" ||
        symbol == "_Block_object_assign" || symbol == "_Block_object_dispose") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [symbol](auto& frame) -> core::Status {
                if (symbol == "_Block_copy") {
                    frame.generalPurpose[0] = reinterpret_cast<uint64_t>(
                        objc::copyWindowsBlock(
                            reinterpret_cast<const void*>(frame.generalPurpose[0])));
                } else if (symbol == "_Block_release") {
                    objc::releaseWindowsBlock(
                        reinterpret_cast<const void*>(frame.generalPurpose[0]));
                } else if (symbol == "_Block_object_assign") {
                    objc::assignWindowsBlockObject(
                        reinterpret_cast<void*>(frame.generalPurpose[0]),
                        reinterpret_cast<const void*>(frame.generalPurpose[1]),
                        static_cast<int>(frame.generalPurpose[2]));
                } else {
                    objc::disposeWindowsBlockObject(
                        reinterpret_cast<const void*>(frame.generalPurpose[0]),
                        static_cast<int>(frame.generalPurpose[1]));
                }
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "_Unwind_Resume") {
        return bindTermination(symbolName, bridge, "C++ exception unwind reached Mosaic",
                               guestAddress);
    }
    if (symbol == "_exit") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge, [](auto& frame) {
            return fatalGuest("_exit(" + std::to_string(frame.generalPurpose[0]) + ")");
        }, guestAddress);
    }
    if (symbol == "getuid") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge, [](auto& frame) {
            // Darwin's first interactive user id; guests treat it as an identity
            // token and do not require the value to match the Windows SID.
            frame.generalPurpose[0] = 501;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "isatty") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge, [](auto& frame) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "confstr") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge, [](auto& frame) {
            const uint64_t buffer = frame.generalPurpose[1];
            const size_t capacity = static_cast<size_t>(frame.generalPurpose[2]);
            if (buffer != 0 && capacity != 0) {
                auto* destination = writableGuestBytes(frame, buffer, 1);
                if (destination == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "confstr buffer is unmapped");
                }
                destination[0] = 0;
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "chmod") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge, [](auto& frame) {
            std::string path;
            auto status = readGuestCString(frame, frame.generalPurpose[0], path,
                                           "chmod path");
            if (!status) return status;
            _chmod(path.c_str(), static_cast<int>(frame.generalPurpose[1]));
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "dprintf") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge, [](auto& frame) {
            const int fd = static_cast<int>(frame.generalPurpose[0]);
            std::string format;
            auto status = readGuestCString(frame, frame.generalPurpose[1], format,
                                           "dprintf format");
            if (!status) return status;
            const size_t written = format.size();
            if (fd == 1) {
                std::fwrite(format.data(), 1, written, stdout);
                std::fflush(stdout);
            } else if (fd == 2) {
                std::fwrite(format.data(), 1, written, stderr);
                std::fflush(stderr);
            }
            frame.generalPurpose[0] = written;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "syslog$DARWIN_EXTSN" || symbol == "syslog") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge, [](auto&) {
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "_res") {
        guestAddress = reinterpret_cast<uint64_t>(&state->resolverState);
        return core::Status::ok();
    }
    if (symbol == "res_9_ninit") return bindResolverInit(symbolName, bridge, guestAddress);
    if (symbol == "res_9_nclose") return bindResolverClose(symbolName, bridge, guestAddress);
    if (symbol == "res_9_setservers") return bindResolverSetServers(symbolName, bridge, guestAddress);
    if (symbol == "res_9_dn_expand" || symbol == "res_9_nmkquery" ||
        symbol == "res_9_nsend") {
        return bindResolverUnsupported(symbolName, bridge, guestAddress);
    }
    if (symbol == "getaddrinfo" || symbol == "freeaddrinfo" ||
        symbol == "getnameinfo" || symbol == "if_nametoindex" ||
        symbol == "socket") {
        return bindNetworkUnsupported(symbolName, bridge, guestAddress);
    }
    if (symbol == "dispatch_get_main_queue") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge, [state](auto& frame) {
            frame.generalPurpose[0] =
                reinterpret_cast<uint64_t>(state->dispatchMainQueue.data());
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "pthread_create") return bindPThreadCreate(symbolName, bridge, state, guestAddress);
    if (symbol == "pthread_join") return bindPThreadJoin(symbolName, bridge, state, guestAddress);
    if (symbol == "pthread_detach") return bindPThreadDetach(symbolName, bridge, state, guestAddress);
    if (symbol == "pthread_attr_init" || symbol == "pthread_attr_destroy" ||
        symbol == "pthread_attr_setdetachstate" || symbol == "pthread_attr_setstacksize" ||
        symbol == "pthread_attr_setinheritsched" || symbol == "pthread_attr_setschedpolicy" ||
        symbol == "pthread_attr_setschedparam" ||
        symbol == "pthread_attr_set_qos_class_np") {
        return bindPThreadAttr(symbolName, bridge, state, guestAddress);
    }
    if (symbol == "open" || symbol == "read" || symbol == "lseek" ||
        symbol == "stat" || symbol == "lstat" || symbol == "fstat") {
        return bindPosixFileSurface(symbolName, bridge, state, guestAddress);
    }
    if (symbol == "opendir" || symbol == "readdir" || symbol == "closedir") {
        return bindPosixDirectorySurface(symbolName, bridge, state, guestAddress);
    }
    if (symbol == "getgid" || symbol == "seteuid" || symbol == "setegid" ||
        symbol == "fork" || symbol == "execl" || symbol == "dup2" ||
        symbol == "pipe" || symbol == "strerror" || symbol == "asl_vlog") {
        return bindPosixProcessSurface(symbolName, bridge, state, guestAddress);
    }
    if (symbol == "timezone") {
        guestAddress = reinterpret_cast<uint64_t>(&state->timezoneData.timezoneSecondsWest);
        return core::Status::ok();
    }
    if (symbol == "daylight") {
        guestAddress = reinterpret_cast<uint64_t>(&state->timezoneData.daylight);
        return core::Status::ok();
    }
    if (symbol == "tzname") {
        guestAddress = reinterpret_cast<uint64_t>(state->timezoneData.names.data());
        return core::Status::ok();
    }
    if (symbol == "_NSConcreteGlobalBlock" ||
        symbol == "_NSConcreteStackBlock" ||
        symbol == "_NSConcreteMallocBlock" ||
        symbol == "_NSConcreteAutoBlock" ||
        symbol == "_NSConcreteFinalizingBlock") {
        const auto storage = objc::windowsHostBlockClassStorage(symbol);
        if (!storage.has_value()) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "libobjc2 concrete Block class is unavailable");
        }
        guestAddress = *storage;
        return core::Status::ok();
    }
    if (symbol == "_DefaultRuneLocale") {
        guestAddress = reinterpret_cast<uint64_t>(&state->runeLocale);
        return core::Status::ok();
    }
    if (symbol == "__stack_chk_guard") {
        guestAddress = reinterpret_cast<uint64_t>(&state->stackGuard);
        return core::Status::ok();
    }
    if (symbol == "__stdinp") { guestAddress = reinterpret_cast<uint64_t>(&state->stdinPointer); return core::Status::ok(); }
    if (symbol == "__stdoutp") { guestAddress = reinterpret_cast<uint64_t>(&state->stdoutPointer); return core::Status::ok(); }
    if (symbol == "__stderrp") { guestAddress = reinterpret_cast<uint64_t>(&state->stderrPointer); return core::Status::ok(); }
    if (symbol == "__cxa_atexit") return bindCxaAtExit(symbolName, bridge, state, guestAddress);
    if (symbol == "tzset") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge, [state](auto& frame) {
            std::lock_guard lock(state->mutex);
            state->timezoneData.refresh();
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "getenv") return bindGetEnv(symbolName, bridge, state, guestAddress);
    if (symbol == "fwrite") return bindFwrite(symbolName, bridge, guestAddress);
    if (symbol == "fprintf") return bindFprintf(symbolName, bridge, guestAddress);
    if (symbol == "signal") return bindSignal(symbolName, bridge, state, guestAddress);
    if (symbol == "sleep") return bindSleep(symbolName, bridge, guestAddress);
    if (symbol == "setjmp" || symbol == "_setjmp") {
        return bindSetJmp(symbolName, bridge, state, guestAddress);
    }
    if (symbol == "longjmp" || symbol == "_longjmp") {
        return bindLongJmp(symbolName, bridge, state, guestAddress);
    }
    if (symbol == "dlopen") return bindDlopen(symbolName, bridge, state, guestAddress);
    if (symbol == "dlsym") return bindDlsym(symbolName, bridge, state, guestAddress);
    if (symbol == "dlerror") return bindDlerror(symbolName, bridge, state, guestAddress);
    if (symbol == "dlclose") return bindDlclose(symbolName, bridge, state, guestAddress);
    if (symbol == "_dyld_find_unwind_sections") {
        return bindDyldFindUnwindSections(symbolName, bridge, state, guestAddress);
    }
    if (symbol == "_dyld_register_func_for_remove_image") {
        return bindDyldRegisterRemoveImage(symbolName, bridge, state, guestAddress);
    }
    if (symbol == "dladdr") return bindDladdr(symbolName, bridge, state, guestAddress);
    if (symbol == "execve") return bindExecve(symbolName, bridge, state, guestAddress);
    if (symbol == "__chkstk_darwin") {
        exec::TranslatedBridgeABI intrinsicABI;
        return bridge.bind(symbolName, intrinsicABI,
            [](auto&) { return core::Status::ok(); }, guestAddress);
    }
    if (symbol == "__stack_chk_fail") {
        return bindTermination(symbolName, bridge, "stack protector failure", guestAddress);
    }
    if (symbol == "exit") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge, [](auto& frame) {
            return fatalGuest("_exit(" + std::to_string(frame.generalPurpose[0]) + ")");
        }, guestAddress);
    }
    if (symbol == "abort_report_np") {
        return bindAbortReport(symbolName, bridge, guestAddress);
    }
    if (symbol == "abort") {
        return bindTermination(symbolName, bridge, "abort", guestAddress);
    }
    if (symbol == "_NSGetArgc" || symbol == "_NSGetArgv" ||
        symbol == "_NSGetMachExecuteHeader") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [state, symbol](auto& frame) {
                frame.generalPurpose[0] = symbol == "_NSGetArgc"
                    ? state->argumentCountAddress
                    : symbol == "_NSGetArgv"
                        ? state->argumentValuesAddress
                        : state->machHeaderAddress;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "environ") {
        guestAddress = reinterpret_cast<uint64_t>(&state->environValue);
        return core::Status::ok();
    }
    if (symbol == "_progname" || symbol == "__progname") {
        guestAddress = reinterpret_cast<uint64_t>(&state->programNameValue);
        return core::Status::ok();
    }
    if (symbol == "__error") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [state](auto& frame) {
                frame.generalPurpose[0] =
                    reinterpret_cast<uint64_t>(&state->errnoValue);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "asl_log") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto&) { return core::Status::ok(); }, guestAddress);
    }
    if (symbol == "clock_gettime" || symbol == "clock_getres") {
        return bindClockSymbols(symbolName, bridge, guestAddress);
    }
    if (symbol == "time") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                // POSIX time(2): seconds since the epoch, optionally stored
                // through tloc. Darwin's time_t is a signed 64-bit long.
                const auto seconds = static_cast<int64_t>(std::time(nullptr));
                const uint64_t destination = frame.generalPurpose[0];
                if (destination != 0) {
                    auto* slot = writableGuestBytes(frame, destination,
                                                    sizeof(seconds));
                    if (slot == nullptr) {
                        return core::Status::error(
                            core::StatusCode::InvalidFormat,
                            "time touches unmapped guest memory");
                    }
                    std::memcpy(slot, &seconds, sizeof(seconds));
                }
                frame.generalPurpose[0] = static_cast<uint64_t>(seconds);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "nanosleep") {
        return bindNanosleep(symbolName, bridge, guestAddress);
    }
    if (symbol == "strtold_l") {
        return bindStrtol(symbolName, bridge, state, guestAddress);
    }
    if (symbol == "strtol" || symbol == "strtoll") {
        return bindStrtol(symbolName, bridge, state, guestAddress);
    }
    if (symbol == "fopen" || symbol == "fclose" || symbol == "fread" ||
        symbol == "fseek" || symbol == "ftell" || symbol == "rewind" ||
        symbol == "flockfile" || symbol == "funlockfile" || symbol == "putc" ||
        symbol == "getline") {
        return bindStdioFile(symbolName, bridge, state, guestAddress);
    }
    if (symbol == "pthread_getspecific" || symbol == "pthread_setspecific" ||
        symbol == "pthread_key_init_np") {
        return bindPThreadTls(symbolName, bridge, state, guestAddress);
    }
    if (symbol == "pthread_get_stackaddr_np" ||
        symbol == "pthread_get_stacksize_np") {
        const bool wantsAddress = symbol == "pthread_get_stackaddr_np";
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [wantsAddress](auto& frame) {
                ULONG_PTR low = 0;
                ULONG_PTR high = 0;
                GetCurrentThreadStackLimits(&low, &high);
                if (high <= low) {
                    low = reinterpret_cast<ULONG_PTR>(&low);
                    high = low + 1024 * 1024;
                }
                frame.generalPurpose[0] = wantsAddress
                    ? static_cast<uint64_t>(high)
                    : static_cast<uint64_t>(high - low);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "write") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [state](auto& frame) {
                const int fd = static_cast<int>(frame.generalPurpose[0]);
                const size_t count = static_cast<size_t>(frame.generalPurpose[2]);
                std::vector<uint8_t> data;
                auto status = copyGuestBytes(frame, frame.generalPurpose[1], count,
                                             data, "write buffer");
                if (!status) return status;
                int64_t written = -1;
                if (fd == 1) {
                    written = static_cast<int64_t>(
                        std::fwrite(data.data(), 1, data.size(), stdout));
                    std::fflush(stdout);
                } else if (fd == 2) {
                    written = static_cast<int64_t>(
                        std::fwrite(data.data(), 1, data.size(), stderr));
                    std::fflush(stderr);
                } else if (fd >= 0) {
                    written = _write(fd, data.data(),
                                     static_cast<unsigned int>(data.size()));
                }
                if (written < 0) {
                    setDarwinErrno(state, 9);  // EBADF
                    frame.generalPurpose[0] = ~uint64_t{0};
                } else {
                    frame.generalPurpose[0] = static_cast<uint64_t>(written);
                }
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "close") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [state](auto& frame) {
                const int fd = static_cast<int>(frame.generalPurpose[0]);
                if (fd < 3) {
                    setDarwinErrno(state, 9);  // EBADF
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                const int result = _close(fd);
                if (result != 0) setDarwinErrno(state, 9);
                frame.generalPurpose[0] =
                    result == 0 ? 0 : ~uint64_t{0};
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "stat") {
        return bindPosixFileSurface(symbolName, bridge, state, guestAddress);
    }
    if (symbol == "posix_spawn") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [state](auto& frame) {
                setDarwinErrno(state, 78);  // ENOSYS
                frame.generalPurpose[0] = 78;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "waitpid") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [state](auto& frame) {
                if (frame.generalPurpose[1] != 0) {
                    auto* status = writableGuestBytes(
                        frame, frame.generalPurpose[1], sizeof(int32_t));
                    if (status != nullptr) {
                        const int32_t zero = 0;
                        std::memcpy(status, &zero, sizeof(zero));
                    }
                }
                setDarwinErrno(state, 10);  // ECHILD
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "sigaction") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                if (frame.generalPurpose[2] != 0) {
                    auto* previous = writableGuestBytes(
                        frame, frame.generalPurpose[2], 32);
                    if (previous != nullptr) std::memset(previous, 0, 32);
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "sigaltstack") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                if (frame.generalPurpose[1] != 0) {
                    auto* previous = writableGuestBytes(
                        frame, frame.generalPurpose[1], 24);
                    if (previous != nullptr) std::memset(previous, 0, 24);
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "asprintf") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                auto* out = writableGuestBytes(frame, frame.generalPurpose[0],
                                               sizeof(uint64_t));
                if (out != nullptr) {
                    const uint64_t zero = 0;
                    std::memcpy(out, &zero, sizeof(zero));
                }
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "vsnprintf") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                const uint64_t buffer = frame.generalPurpose[0];
                const size_t size = static_cast<size_t>(frame.generalPurpose[1]);
                if (buffer != 0 && size != 0) {
                    auto* destination = writableGuestBytes(frame, buffer, 1);
                    if (destination != nullptr) destination[0] = 0;
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "sscanf") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "__divti3" || symbol == "__modti3" ||
        symbol == "__udivti3" || symbol == "__umodti3") {
        const std::string operation(symbol);
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [operation](auto& frame) {
                const UInt128Value dividend{frame.generalPurpose[0],
                                            frame.generalPurpose[1]};
                const UInt128Value divisor{frame.generalPurpose[2],
                                           frame.generalPurpose[3]};
                if (divisor.low == 0 && divisor.high == 0) {
                    frame.generalPurpose[0] = 0;
                    frame.generalPurpose[1] = 0;
                    return core::Status::ok();
                }
                UInt128Value quotient;
                UInt128Value remainder;
                if (operation == "__udivti3" || operation == "__umodti3") {
                    unsignedDivMod128(dividend, divisor, quotient, remainder);
                } else {
                    signedDivMod128(dividend, divisor, quotient, remainder);
                }
                const bool wantsRemainder =
                    operation == "__modti3" || operation == "__umodti3";
                frame.generalPurpose[0] =
                    wantsRemainder ? remainder.low : quotient.low;
                frame.generalPurpose[1] =
                    wantsRemainder ? remainder.high : quotient.high;
                return core::Status::ok();
            }, guestAddress);
    }
    {
        auto bindToken = [&](uint64_t address) {
            guestAddress = address;
            return core::Status::ok();
        };
        if (symbol == "_dispatch_data_empty") {
            return bindToken(reinterpret_cast<uint64_t>(&state->dispatchDataEmpty));
        }
        if (symbol == "_dispatch_data_destructor_free") {
            return bindToken(
                reinterpret_cast<uint64_t>(&state->dispatchDataDestructorFree));
        }
        if (symbol == "_dispatch_data_destructor_munmap") {
            return bindToken(
                reinterpret_cast<uint64_t>(&state->dispatchDataDestructorMunmap));
        }
        if (symbol == "_dispatch_queue_attr_concurrent") {
            return bindToken(
                reinterpret_cast<uint64_t>(&state->dispatchQueueAttrConcurrent));
        }
        static constexpr std::string_view kDispatchSourceTypeNames[] = {
            "_dispatch_source_type_data_add", "_dispatch_source_type_data_or",
            "_dispatch_source_type_mach_recv", "_dispatch_source_type_mach_send",
            "_dispatch_source_type_proc", "_dispatch_source_type_read",
            "_dispatch_source_type_signal", "_dispatch_source_type_timer",
            "_dispatch_source_type_vnode", "_dispatch_source_type_write",
        };
        for (size_t index = 0;
             index < std::size(kDispatchSourceTypeNames); ++index) {
            if (symbol == kDispatchSourceTypeNames[index]) {
                return bindToken(reinterpret_cast<uint64_t>(
                    &state->dispatchSourceTypes[index]));
            }
        }
    }
    if (symbol == "os_unfair_lock_lock" || symbol == "os_unfair_lock_unlock") {
        const bool lockOperation = symbol == "os_unfair_lock_lock";
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [state, lockOperation](auto& frame) {
                const uint64_t address = frame.generalPurpose[0];
                if (address != 0) {
                    std::shared_ptr<std::mutex> mutex;
                    {
                        std::lock_guard guard(state->mutex);
                        auto& slot = state->unfairLocks[address];
                        if (!slot) slot = std::make_shared<std::mutex>();
                        mutex = slot;
                    }
                    if (lockOperation) mutex->lock();
                    else mutex->unlock();
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "os_unfair_recursive_lock_lock_with_options" ||
        symbol == "os_unfair_recursive_lock_unlock") {
        const bool lockOperation =
            symbol == "os_unfair_recursive_lock_lock_with_options";
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [state, lockOperation](auto& frame) {
                const uint64_t address = frame.generalPurpose[0];
                if (address != 0) {
                    std::shared_ptr<std::recursive_mutex> mutex;
                    {
                        std::lock_guard guard(state->mutex);
                        auto& slot = state->unfairRecursiveLocks[address];
                        if (!slot) slot = std::make_shared<std::recursive_mutex>();
                        mutex = slot;
                    }
                    if (lockOperation) mutex->lock();
                    else mutex->unlock();
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "os_signpost_enabled") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "os_signpost_id_generate") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [state](auto& frame) {
                std::lock_guard guard(state->mutex);
                frame.generalPurpose[0] = state->nextSignpostId++;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "os_signpost_id_make_with_pointer") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] =
                    frame.generalPurpose[1] == 0
                        ? 0
                        : ((frame.generalPurpose[1] >> 4) | 1);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "_os_signpost_emit_with_name_impl" || symbol == "os_release") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto&) { return core::Status::ok(); }, guestAddress);
    }
    if (symbol == "os_unfair_lock_assert_owner" ||
        symbol == "os_unfair_recursive_lock_assert_owner") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto&) { return core::Status::ok(); }, guestAddress);
    }
    if (symbol == "qos_class_self") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                // QOS_CLASS_DEFAULT. The guest treats the class as a hint.
                frame.generalPurpose[0] = 0x15;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "pthread_main_np") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [state](auto& frame) {
                frame.generalPurpose[0] =
                    GetCurrentThreadId() == state->mainThreadId ? 1 : 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "issetugid") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "getpid") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] =
                    static_cast<uint64_t>(static_cast<int32_t>(GetCurrentProcessId()));
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "arc4random_buf") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                const uint64_t address = frame.generalPurpose[0];
                size_t remaining = static_cast<size_t>(frame.generalPurpose[1]);
                std::random_device device;
                uint64_t cursor = address;
                while (remaining != 0) {
                    const size_t chunk = std::min<size_t>(remaining, 4096);
                    auto* bytes = writableGuestBytes(frame, cursor, chunk);
                    if (bytes == nullptr) {
                        return core::Status::error(
                            core::StatusCode::InvalidFormat,
                            "arc4random_buf destination is unmapped");
                    }
                    size_t offset = 0;
                    while (offset < chunk) {
                        const uint32_t value = device();
                        const size_t copy = std::min<size_t>(sizeof(value),
                                                             chunk - offset);
                        std::memcpy(bytes + offset, &value, copy);
                        offset += copy;
                    }
                    cursor += chunk;
                    remaining -= chunk;
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "memset_s") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                const uint64_t destination = frame.generalPurpose[0];
                const uint64_t destinationSize = frame.generalPurpose[1];
                const int value = static_cast<int>(frame.generalPurpose[2]);
                const uint64_t count = frame.generalPurpose[3];
                if (count > destinationSize) {
                    frame.generalPurpose[0] = 22;  // EINVAL
                    return core::Status::ok();
                }
                if (count != 0) {
                    auto* bytes = writableGuestBytes(
                        frame, destination, static_cast<size_t>(count));
                    if (bytes == nullptr) {
                        frame.generalPurpose[0] = 14;  // EFAULT
                        return core::Status::ok();
                    }
                    std::memset(bytes, value, static_cast<size_t>(count));
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "backtrace") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "csops") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] =
                    static_cast<uint64_t>(static_cast<int64_t>(-1));
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "getsectiondata") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                if (frame.generalPurpose[3] != 0) {
                    auto* size = writableGuestBytes(frame, frame.generalPurpose[3],
                                                   sizeof(uint64_t));
                    if (size != nullptr) {
                        const uint64_t zero = 0;
                        std::memcpy(size, &zero, sizeof(zero));
                    }
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "task_threads") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                for (size_t index = 1; index <= 2; ++index) {
                    if (frame.generalPurpose[index] == 0) continue;
                    auto* slot = writableGuestBytes(
                        frame, frame.generalPurpose[index], sizeof(uint64_t));
                    if (slot != nullptr) {
                        const uint64_t zero = 0;
                        std::memcpy(slot, &zero, sizeof(zero));
                    }
                }
                frame.generalPurpose[0] = 0;  // KERN_SUCCESS, zero threads.
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "thread_info") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                if (frame.generalPurpose[3] != 0) {
                    auto* count = writableGuestBytes(
                        frame, frame.generalPurpose[3], sizeof(uint32_t));
                    if (count != nullptr) {
                        const uint32_t zero = 0;
                        std::memcpy(count, &zero, sizeof(zero));
                    }
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "thread_resume" || symbol == "thread_suspend" ||
        symbol == "mach_port_deallocate" || symbol == "vm_deallocate" ||
        symbol == "voucher_adopt" || symbol == "voucher_copy") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "mach_thread_self") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [state](auto& frame) {
                frame.generalPurpose[0] = state->primitives.currentThreadToken();
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "malloc_default_zone" || symbol == "malloc_zone_from_ptr") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [state, symbol](auto& frame) {
                frame.generalPurpose[0] = reinterpret_cast<uint64_t>(
                    symbol == "malloc_default_zone"
                        ? &state->mallocDefaultZone
                        : &state->mallocZoneAny);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "malloc_good_size") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] =
                    roundedHeapSize(frame.generalPurpose[0]);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "mmap") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                const uint64_t requested = frame.generalPurpose[0];
                const size_t size = static_cast<size_t>(frame.generalPurpose[1]);
                const int protection = static_cast<int>(frame.generalPurpose[2]);
                const int flags = static_cast<int>(frame.generalPurpose[3]);
                const uint64_t fd = frame.generalPurpose[4];
                if (size == 0 || fd != ~uint64_t{0} ||
                    (flags & 0x1000) == 0) {  // MAP_ANON
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                DWORD protect = PAGE_READWRITE;
                if ((protection & 4) != 0) protect = PAGE_EXECUTE_READWRITE;
                else if ((protection & 2) == 0) protect = PAGE_READONLY;
                void* mapping = VirtualAlloc(reinterpret_cast<void*>(requested),
                                             size, MEM_RESERVE | MEM_COMMIT,
                                             protect);
                frame.generalPurpose[0] = mapping == nullptr
                    ? ~uint64_t{0}
                    : reinterpret_cast<uint64_t>(mapping);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "mprotect") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                const uint64_t address = frame.generalPurpose[0];
                const size_t size = static_cast<size_t>(frame.generalPurpose[1]);
                const int protection = static_cast<int>(frame.generalPurpose[2]);
                DWORD protect = PAGE_READWRITE;
                if ((protection & 4) != 0) {
                    protect = (protection & 2) != 0
                        ? PAGE_EXECUTE_READWRITE : PAGE_EXECUTE_READ;
                } else if ((protection & 2) == 0) {
                    protect = PAGE_READONLY;
                }
                DWORD previous = 0;
                const BOOL changed = VirtualProtect(
                    reinterpret_cast<void*>(address), size, protect, &previous);
                frame.generalPurpose[0] =
                    changed ? 0 : static_cast<uint64_t>(static_cast<int64_t>(-1));
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "munmap") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                const BOOL released = VirtualFree(
                    reinterpret_cast<void*>(frame.generalPurpose[0]), 0,
                    MEM_RELEASE);
                frame.generalPurpose[0] = released
                    ? 0 : static_cast<uint64_t>(static_cast<int64_t>(-1));
                return core::Status::ok();
            }, guestAddress);
    }
    handled = false;
    return core::Status::ok();
}

}  // namespace mosaic::runtime::detail

#endif
