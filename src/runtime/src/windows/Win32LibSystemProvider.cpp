// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32LibSystemProvider.h"

#if defined(_WIN32)

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <bcrypt.h>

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

std::string darwinAbsolutePathFromHost(std::string path);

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
        dispatchDataDestructorVmDeallocate.value = {kTokenBase | 0x05, 1};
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
    DispatchToken dispatchDataDestructorVmDeallocate{};
    DispatchToken dispatchQueueAttrConcurrent{};
    std::array<DispatchToken, 15> dispatchSourceTypes{};
    DispatchToken mallocDefaultZone{};
    DispatchToken mallocZoneAny{};
    uint64_t nextDispatchToken = 0x51510001ULL;
    uint64_t nextSignpostId = 1;
    std::unordered_map<uint64_t, std::string> dispatchQueueLabels;
    std::unordered_map<uint64_t, uint64_t> dispatchQueueLabelPointers;
    std::unordered_map<uint64_t, std::unordered_map<uint64_t, uint64_t>>
        dispatchSpecifics;
    std::unordered_map<uint64_t, uint64_t> dispatchQueueTargets;
    std::unordered_map<uint64_t, uint64_t> dispatchSourceHandlers;
    std::unordered_map<uint64_t, uint64_t> dispatchSourceCancelHandlers;
    std::unordered_map<uint64_t, uint64_t> dispatchSourceQueues;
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
    const char* executablePathValue = nullptr;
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
    // Guest-heap data globals materialized by provider symbol bindings
    // (e.g. vm_page_mask, xpc type identities, optarg).
    std::unordered_map<std::string, uint64_t> providerDataSlots;
};

// Returns a stable guest-heap address for a provider-owned data symbol. The
// guest heap is part of the translated memory map, so the guest can read and
// write these globals like any other Darwin data symbol.
uint64_t providerGuestDataSlot(
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    std::string_view key, size_t size) {
    if (!state || size == 0) return 0;
    std::lock_guard lock(state->mutex);
    const auto existing = state->providerDataSlots.find(std::string(key));
    if (existing != state->providerDataSlots.end()) return existing->second;
    const uint64_t address = state->primitives.allocateGuestMemory(size, 16);
    if (address == 0) return 0;
    std::memset(reinterpret_cast<void*>(address), 0, size);
    state->providerDataSlots.emplace(std::string(key), address);
    return address;
}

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

// Formats the integer/string subset of Darwin printf used by diagnostics and
// NSLog-style call sites. Varargs arrive in the remaining general-purpose
// registers; reads past x7 yield an empty placeholder instead of guessing.
std::string formatGuestPrintf(
    const exec::AArch64GuestServiceCallFrame& frame,
    std::string_view format, uint64_t firstArgumentAddress) {
    std::string out;
    out.reserve(format.size() + 32);
    size_t nextArgument = 0;
    // Darwin's arm64 ABI passes variadic arguments on the stack rather than in
    // x1-x7; each argument occupies an 8-byte stack slot.
    const auto takeArgument = [&]() -> uint64_t {
        const uint64_t address =
            firstArgumentAddress + static_cast<uint64_t>(nextArgument) * 8U;
        ++nextArgument;
        if (firstArgumentAddress == 0) return 0;
        if (const auto* bytes = readableGuestBytes(frame, address, 8);
            bytes != nullptr) {
            uint64_t value = 0;
            std::memcpy(&value, bytes, sizeof(value));
            return value;
        }
        MEMORY_BASIC_INFORMATION info{};
        if (VirtualQuery(reinterpret_cast<const void*>(address), &info,
                         sizeof(info)) != 0 &&
            info.State == MEM_COMMIT &&
            (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) == 0) {
            uint64_t value = 0;
            std::memcpy(&value, reinterpret_cast<const void*>(address),
                        sizeof(value));
            return value;
        }
        return 0;
    };
    for (size_t index = 0; index < format.size();) {
        if (format[index] != '%') {
            out.push_back(format[index++]);
            continue;
        }
        if (index + 1 < format.size() && format[index + 1] == '%') {
            out.push_back('%');
            index += 2;
            continue;
        }
        const size_t specStart = index;
        size_t cursor = index + 1;
        while (cursor < format.size() &&
               std::strchr("-+ #0'", format[cursor]) != nullptr) {
            ++cursor;
        }
        if (cursor < format.size() && format[cursor] == '*') {
            (void)takeArgument();
            ++cursor;
        } else {
            while (cursor < format.size() &&
                   std::isdigit(static_cast<unsigned char>(format[cursor]))) {
                ++cursor;
            }
        }
        if (cursor < format.size() && format[cursor] == '.') {
            ++cursor;
            if (cursor < format.size() && format[cursor] == '*') {
                (void)takeArgument();
                ++cursor;
            } else {
                while (cursor < format.size() &&
                       std::isdigit(static_cast<unsigned char>(format[cursor]))) {
                    ++cursor;
                }
            }
        }
        const size_t lengthStart = cursor;
        bool wide = false;
        while (cursor < format.size() &&
               (format[cursor] == 'l' || format[cursor] == 'h' ||
                format[cursor] == 'z' || format[cursor] == 't' ||
                format[cursor] == 'j')) {
            if (format[cursor] == 'l' || format[cursor] == 'z' ||
                format[cursor] == 't' || format[cursor] == 'j') {
                wide = true;
            }
            if (format[cursor] == 'l' && cursor + 1 < format.size() &&
                format[cursor + 1] == 'l') {
                ++cursor;
            }
            ++cursor;
        }
        if (cursor >= format.size()) {
            out.append(format.substr(index));
            break;
        }
        const char conversion = format[cursor];
        const std::string prefix(
            format.substr(specStart + 1, lengthStart - specStart - 1));
        const std::string rawSpec(format.substr(specStart, cursor + 1 - specStart));
        ++cursor;
        index = cursor;
        if (conversion == 's') {
            const uint64_t pointer = takeArgument();
            std::string value;
            if (pointer != 0 &&
                readGuestCString(frame, pointer, value, "printf %s")) {
                const std::string fmt = "%" + prefix + "s";
                std::vector<char> buffer(value.size() + 256);
                const int needed = std::snprintf(
                    buffer.data(), buffer.size(), fmt.c_str(), value.c_str());
                if (needed > 0) out.append(buffer.data(),
                    static_cast<size_t>(needed) < buffer.size()
                        ? static_cast<size_t>(needed) : buffer.size() - 1);
            } else {
                out.append(pointer == 0 ? "(null)" : "<bad-string>");
            }
            continue;
        }
        if (conversion == 'd' || conversion == 'i' || conversion == 'u' ||
            conversion == 'x' || conversion == 'X' || conversion == 'o') {
            const uint64_t raw = takeArgument();
            const std::string fmt = "%" + prefix + "ll" + conversion;
            char buffer[128]{};
            const auto value = wide
                ? static_cast<long long>(raw)
                : static_cast<long long>(static_cast<int32_t>(raw));
            const auto unsignedValue = wide
                ? static_cast<unsigned long long>(raw)
                : static_cast<unsigned long long>(static_cast<uint32_t>(raw));
            const bool signedConversion =
                conversion == 'd' || conversion == 'i';
            const int written = signedConversion
                ? std::snprintf(buffer, sizeof(buffer), fmt.c_str(), value)
                : std::snprintf(buffer, sizeof(buffer), fmt.c_str(), unsignedValue);
            if (written > 0) out.append(buffer, static_cast<size_t>(written));
            continue;
        }
        if (conversion == 'c') {
            const uint64_t raw = takeArgument();
            const std::string fmt = "%" + prefix + "c";
            char buffer[32]{};
            const int written = std::snprintf(
                buffer, sizeof(buffer), fmt.c_str(), static_cast<int>(raw & 0xffU));
            if (written > 0) out.append(buffer, static_cast<size_t>(written));
            continue;
        }
        if (conversion == 'p') {
            const uint64_t raw = takeArgument();
            const std::string fmt = "%" + prefix + "llx";
            char buffer[64]{};
            const int written = std::snprintf(
                buffer, sizeof(buffer), fmt.c_str(),
                static_cast<unsigned long long>(raw));
            out.append("0x");
            if (written > 0) out.append(buffer, static_cast<size_t>(written));
            continue;
        }
        // Floating-point varargs arrive in vector registers and %@ requires the
        // Objective-C bridge; preserve the raw directive rather than guessing.
        out.append(rawSpec);
    }
    return out;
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
        const std::string formatted =
            formatGuestPrintf(frame, format, 2);
        const size_t written = std::fwrite(formatted.data(), 1, formatted.size(), stderr);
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
        auto arenaStatus = state->returnArena.store(
            darwinAbsolutePathFromHost(info.imagePath), imageName);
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
        [reason = std::move(reason)](auto& frame) {
            std::string message = reason;
            char detail[160]{};
            std::snprintf(detail, sizeof(detail),
                          " lr=0x%llx sp=0x%llx x0=0x%llx",
                          static_cast<unsigned long long>(frame.linkRegister),
                          static_cast<unsigned long long>(frame.stackPointer),
                          static_cast<unsigned long long>(frame.generalPurpose[0]));
            message += detail;
            uint64_t fp = frame.calleeSavedGeneralPurpose[10];
            for (unsigned depth = 0; depth < 24 && fp != 0; ++depth) {
                const auto* bytes = readableGuestBytes(frame, fp, 16);
                if (bytes == nullptr) break;
                uint64_t next = 0;
                uint64_t savedLr = 0;
                std::memcpy(&next, bytes, sizeof(next));
                std::memcpy(&savedLr, bytes + 8, sizeof(savedLr));
                std::fprintf(stderr, "[MosaicAbortFrame] #%u fp=0x%llx lr=0x%llx\n",
                             depth, static_cast<unsigned long long>(fp),
                             static_cast<unsigned long long>(savedLr));
                if (next <= fp || next - fp > (16U * 1024U * 1024U)) break;
                fp = next;
            }
            return fatalGuest(message);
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

thread_local uint64_t tlsCurrentDispatchQueue = 0;

uint64_t allocateDispatchToken(
    const std::shared_ptr<Win32LibSystemProviderState>& state) {
    std::lock_guard lock(state->mutex);
    return state->nextDispatchToken++;
}

uint64_t dispatchMainQueueToken(
    const std::shared_ptr<Win32LibSystemProviderState>& state) {
    return reinterpret_cast<uint64_t>(state->dispatchMainQueue.data());
}

uint64_t dispatchGlobalQueueToken(
    const std::shared_ptr<Win32LibSystemProviderState>& state) {
    return reinterpret_cast<uint64_t>(state->dispatchGlobalQueue.data());
}

uint64_t dispatchCurrentQueueToken(
    const std::shared_ptr<Win32LibSystemProviderState>& state) {
    return tlsCurrentDispatchQueue != 0
        ? tlsCurrentDispatchQueue : dispatchMainQueueToken(state);
}

uint64_t dispatchLookupSpecific(
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t queue, uint64_t key) {
    std::lock_guard lock(state->mutex);
    const uint64_t mainQueue = dispatchMainQueueToken(state);
    uint64_t current = queue;
    for (unsigned depth = 0; current != 0 && depth < 64; ++depth) {
        const auto specific = state->dispatchSpecifics.find(current);
        if (specific != state->dispatchSpecifics.end()) {
            const auto found = specific->second.find(key);
            if (found != specific->second.end()) return found->second;
        }
        const auto target = state->dispatchQueueTargets.find(current);
        if (target == state->dispatchQueueTargets.end() ||
            target->second == current) {
            break;
        }
        current = target->second;
    }
    if (queue != mainQueue) {
        const auto specific = state->dispatchSpecifics.find(mainQueue);
        if (specific != state->dispatchSpecifics.end()) {
            const auto found = specific->second.find(key);
            if (found != specific->second.end()) return found->second;
        }
    }
    return 0;
}

uint64_t dispatchQueueLabelAddress(
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    exec::AArch64GuestServiceCallFrame& frame, uint64_t queue) {
    std::string label;
    uint64_t cached = 0;
    {
        std::lock_guard lock(state->mutex);
        const auto pointer = state->dispatchQueueLabelPointers.find(queue);
        if (pointer != state->dispatchQueueLabelPointers.end()) {
            return pointer->second;
        }
        const auto found = state->dispatchQueueLabels.find(queue);
        if (found != state->dispatchQueueLabels.end()) {
            label = found->second;
        } else if (queue == dispatchMainQueueToken(state)) {
            label = "com.apple.main-thread";
        } else if (queue == dispatchGlobalQueueToken(state)) {
            label = "com.apple.root.default-qos";
        } else {
            label = "com.apple.root.default-qos";
        }
        (void)cached;
    }
    const uint64_t address = state->primitives.allocateGuestMemory(
        label.size() + 1, 1);
    if (address == 0) return 0;
    if (auto* out = writableGuestBytes(frame, address, label.size() + 1);
        out != nullptr) {
        std::memcpy(out, label.data(), label.size());
        out[label.size()] = 0;
    }
    {
        std::lock_guard lock(state->mutex);
        state->dispatchQueueLabelPointers[queue] = address;
    }
    return address;
}

static bool isKnownDispatchObjectAddress(
    const Win32LibSystemProviderState& state, uint64_t object) noexcept {
    return object == reinterpret_cast<uint64_t>(state.dispatchMainQueue.data()) ||
           object == reinterpret_cast<uint64_t>(state.dispatchGlobalQueue.data()) ||
           object == reinterpret_cast<uint64_t>(&state.dispatchDataEmpty) ||
           object == reinterpret_cast<uint64_t>(&state.dispatchDataDestructorFree) ||
           object == reinterpret_cast<uint64_t>(&state.dispatchDataDestructorMunmap) ||
           object == reinterpret_cast<uint64_t>(&state.dispatchDataDestructorVmDeallocate) ||
           object == reinterpret_cast<uint64_t>(&state.dispatchQueueAttrConcurrent) ||
           object == reinterpret_cast<uint64_t>(&state.mallocDefaultZone) ||
           object == reinterpret_cast<uint64_t>(&state.mallocZoneAny) ||
           object == reinterpret_cast<uint64_t>(&state.xpcErrorType);
}

static bool isKnownDispatchSourceAddress(
    const Win32LibSystemProviderState& state, uint64_t object) noexcept {
    for (const auto& token : state.dispatchSourceTypes) {
        if (object == reinterpret_cast<uint64_t>(&token)) return true;
    }
    return false;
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

core::Status invokeGuestBlockNowOnQueue(
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t queue, uint64_t invoke, uint64_t block) {
    const uint64_t previous = tlsCurrentDispatchQueue;
    if (queue != 0) tlsCurrentDispatchQueue = queue;
    const auto status = invokeGuestBlockNow(state, invoke, block);
    tlsCurrentDispatchQueue = previous;
    return status;
}

core::Status invokeGuestBlockArgsOnQueue(
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t queue,
    uint64_t block, const std::array<uint64_t, 8>& userArgs,
    size_t userArgCount) {
    if (block == 0) return core::Status::ok();
    const uint64_t invoke = blockInvokePointer(
        const_cast<exec::AArch64GuestServiceCallFrame&>(frame), block);
    if (invoke == 0) return core::Status::ok();
    Win32GuestDynamicLoader loader;
    const auto status = state->dynamicLinker.snapshot(loader);
    if (!status) return status;
    if (!loader.invokeGuestArgs) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "libSystem dispatch has no translated guest executor");
    }
    std::array<uint64_t, 8> arguments{};
    arguments[0] = block;
    for (size_t index = 0; index < userArgCount && index + 1 < arguments.size();
         ++index) {
        arguments[index + 1] = userArgs[index];
    }
    uint64_t result = 0;
    const uint64_t previous = tlsCurrentDispatchQueue;
    if (queue != 0) tlsCurrentDispatchQueue = queue;
    const auto invokeStatus = loader.invokeGuestArgs(
        invoke, arguments, userArgCount + 1, 0, result);
    tlsCurrentDispatchQueue = previous;
    return invokeStatus;
}

core::Status invokeGuestBlockAsync(
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t invoke,
    uint64_t block, bool blockObject, uint64_t queue = 0) {
    if (invoke == 0 || block == 0) return core::Status::ok();
    uint64_t argument = block;
    if (blockObject) {
        uint64_t copied = 0;
        // Guest blocks are Darwin arm64 blocks: their descriptor has 64-bit
        // reserved/size fields. libobjc2's Windows build reads the descriptor
        // with 32-bit unsigned long, so host _Block_copy would call the size
        // field as copy_helper. Copy guest blocks with the guest-aware copier.
        const auto status = win32LibSystemCopyGuestBlock(
            state, frame, block, copied);
        if (!status) return status;
        if (copied == 0) return core::Status::ok();
        argument = copied;
    }
    try {
        std::thread([state, invoke, argument, queue] {
            tlsCurrentDispatchQueue = queue;
            (void)invokeGuestBlockNow(state, invoke, argument);
        }).detach();
        return core::Status::ok();
    } catch (const std::system_error&) {
        return invokeGuestBlockNowOnQueue(state, queue, invoke, argument);
    }
}

core::Status bindDispatch(std::string_view identity,
                          exec::AArch64HostCallBridge& bridge,
                          const std::shared_ptr<Win32LibSystemProviderState>& state,
                          uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(identity));
    return bindWin32ProviderCall("libSystem", identity, bridge,
        [state, symbol](auto& frame) -> core::Status {
            if (symbol == "dispatch_get_global_queue") {
                frame.generalPurpose[0] = dispatchGlobalQueueToken(state);
                return core::Status::ok();
            }
            if (symbol == "dispatch_queue_create" ||
                symbol == "dispatch_queue_create_with_target") {
                const uint64_t token = allocateDispatchToken(state);
                std::string label;
                if (frame.generalPurpose[0] != 0) {
                    (void)readGuestCString(frame, frame.generalPurpose[0], label,
                                           "dispatch_queue_create label");
                }
                if (label.empty()) label = "com.apple.root.default-qos";
                const uint64_t target =
                    symbol == "dispatch_queue_create_with_target"
                        ? frame.generalPurpose[2]
                        : dispatchMainQueueToken(state);
                {
                    std::lock_guard lock(state->mutex);
                    state->dispatchQueueLabels[token] = std::move(label);
                    state->dispatchQueueTargets[token] =
                        target != 0 ? target : dispatchMainQueueToken(state);
                }
                frame.generalPurpose[0] = token;
                return core::Status::ok();
            }
            if (symbol == "dispatch_group_create") {
                frame.generalPurpose[0] = allocateDispatchToken(state);
                return core::Status::ok();
            }
            if (symbol == "dispatch_group_wait" ||
                symbol == "dispatch_semaphore_wait") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "dispatch_time" || symbol == "dispatch_walltime") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "dispatch_queue_set_specific") {
                const uint64_t queue = frame.generalPurpose[0] != 0
                    ? frame.generalPurpose[0] : dispatchCurrentQueueToken(state);
                const uint64_t key = frame.generalPurpose[1];
                const uint64_t context = frame.generalPurpose[2];
                std::lock_guard lock(state->mutex);
                auto& specifics = state->dispatchSpecifics[queue];
                if (context == 0) specifics.erase(key);
                else specifics[key] = context;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "dispatch_queue_get_specific") {
                const uint64_t queue = frame.generalPurpose[0];
                const uint64_t key = frame.generalPurpose[1];
                frame.generalPurpose[0] =
                    dispatchLookupSpecific(state, queue, key);
                return core::Status::ok();
            }
            if (symbol == "dispatch_get_specific") {
                const uint64_t key = frame.generalPurpose[0];
                frame.generalPurpose[0] = dispatchLookupSpecific(
                    state, dispatchCurrentQueueToken(state), key);
                return core::Status::ok();
            }
            if (symbol == "dispatch_queue_get_label") {
                uint64_t queue = frame.generalPurpose[0];
                if (queue == 0 || queue == ~uint64_t{0}) {
                    queue = dispatchCurrentQueueToken(state);
                }
                frame.generalPurpose[0] =
                    dispatchQueueLabelAddress(state, frame, queue);
                return core::Status::ok();
            }
            if (symbol == "dispatch_get_current_queue") {
                frame.generalPurpose[0] = dispatchCurrentQueueToken(state);
                return core::Status::ok();
            }
            if (symbol == "dispatch_set_target_queue") {
                const uint64_t object = frame.generalPurpose[0];
                const uint64_t target = frame.generalPurpose[1];
                std::lock_guard lock(state->mutex);
                state->dispatchQueueTargets[object] =
                    target != 0 ? target : dispatchMainQueueToken(state);
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "dispatch_queue_attr_make_with_autorelease_frequency" ||
                symbol == "dispatch_queue_attr_make_with_qos_class" ||
                symbol == "dispatch_queue_attr_make_initially_inactive") {
                frame.generalPurpose[0] = frame.generalPurpose[0];
                return core::Status::ok();
            }
            if (symbol == "dispatch_group_async") {
                const uint64_t queue = frame.generalPurpose[1];
                const uint64_t block = frame.generalPurpose[2];
                return invokeGuestBlockNowOnQueue(
                    state, queue, blockInvokePointer(frame, block), block);
            }
            if (symbol == "dispatch_group_notify") {
                const uint64_t queue = frame.generalPurpose[1];
                const uint64_t block = frame.generalPurpose[2];
                return invokeGuestBlockNowOnQueue(
                    state, queue, blockInvokePointer(frame, block), block);
            }
            if (symbol == "dispatch_async" || symbol == "dispatch_sync" ||
                symbol == "dispatch_barrier_async" ||
                symbol == "dispatch_barrier_sync") {
                // Guest execution is serialized on the current thread because
                // Dart/Dispatch callbacks share the translated runtime state.
                // Running async work inline avoids racing the active Dynarmic
                // frame and object maps across host threads.
                const uint64_t queue = frame.generalPurpose[0];
                const uint64_t block = frame.generalPurpose[1];
                const uint64_t invoke = blockInvokePointer(frame, block);
                return invokeGuestBlockNowOnQueue(state, queue, invoke, block);
            }
            if (symbol == "dispatch_async_f" || symbol == "dispatch_sync_f" ||
                symbol == "dispatch_barrier_async_f" ||
                symbol == "dispatch_barrier_sync_f") {
                // dispatch_(barrier_)async_f(queue, context, work) - context
                // precedes the function pointer unlike the block overloads.
                const uint64_t queue = frame.generalPurpose[0];
                const uint64_t context = frame.generalPurpose[1];
                const uint64_t function = frame.generalPurpose[2];
                return invokeGuestBlockNowOnQueue(state, queue, function,
                                                 context);
            }
            if (symbol == "dispatch_after") {
                const uint64_t queue = frame.generalPurpose[1];
                const uint64_t block = frame.generalPurpose[2];
                return invokeGuestBlockNowOnQueue(
                    state, queue, blockInvokePointer(frame, block), block);
            }
            if (symbol == "dispatch_after_f") {
                const uint64_t queue = frame.generalPurpose[1];
                const uint64_t context = frame.generalPurpose[2];
                const uint64_t function = frame.generalPurpose[3];
                return invokeGuestBlockNowOnQueue(state, queue, function,
                                                 context);
            }
            if (symbol == "dispatch_apply" || symbol == "dispatch_apply_f") {
                const uint64_t iterations = frame.generalPurpose[0];
                const uint64_t queue = frame.generalPurpose[1];
                if (symbol == "dispatch_apply") {
                    const uint64_t block = frame.generalPurpose[2];
                    for (uint64_t index = 0; index < iterations; ++index) {
                        std::array<uint64_t, 8> arguments{};
                        arguments[0] = index;
                        const auto status = invokeGuestBlockArgsOnQueue(
                            state, frame, queue, block, arguments, 1);
                        if (!status) return status;
                    }
                } else {
                    const uint64_t function = frame.generalPurpose[3];
                    for (uint64_t index = 0; index < iterations; ++index) {
                        if (function == 0) break;
                        std::array<uint64_t, 8> arguments{};
                        arguments[0] = index;
                        arguments[1] = frame.generalPurpose[2];
                        Win32GuestDynamicLoader loader;
                        const auto snapshot = state->dynamicLinker.snapshot(loader);
                        if (!snapshot) return snapshot;
                        if (!loader.invokeGuestArgs) break;
                        uint64_t result = 0;
                        const uint64_t previous = tlsCurrentDispatchQueue;
                        tlsCurrentDispatchQueue = queue;
                        const auto status = loader.invokeGuestArgs(
                            function, arguments, 2, 0, result);
                        tlsCurrentDispatchQueue = previous;
                        if (!status) return status;
                    }
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "dispatch_source_create") {
                void* cls = nullptr;
                auto status = objc::ensureWindowsHostClass(
                    "OS_dispatch_source", "NSObject", cls);
                if (!status) return status;
                (void)objc::ensureWindowsHostClassConformsToProtocol(
                    cls, "OS_dispatch_source");
                (void)objc::ensureWindowsHostClassConformsToProtocol(
                    cls, "OS_dispatch_source_timer");
                void* object = objc::createWindowsHostObject(cls);
                if (object == nullptr) {
                    return core::Status::error(
                        core::StatusCode::ResourceExhausted,
                        "dispatch_source_create could not allocate host object");
                }
                const uint64_t token = reinterpret_cast<uint64_t>(object);
                {
                    std::lock_guard lock(state->mutex);
                    state->dispatchSourceQueues[token] =
                        frame.generalPurpose[3];
                }
                frame.generalPurpose[0] = token;
                return core::Status::ok();
            }
            if (symbol == "dispatch_source_set_event_handler") {
                std::lock_guard lock(state->mutex);
                state->dispatchSourceHandlers[frame.generalPurpose[0]] =
                    frame.generalPurpose[1];
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "dispatch_source_set_cancel_handler") {
                std::lock_guard lock(state->mutex);
                state->dispatchSourceCancelHandlers[frame.generalPurpose[0]] =
                    frame.generalPurpose[1];
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "dispatch_source_cancel") {
                uint64_t handler = 0;
                uint64_t queue = 0;
                {
                    std::lock_guard lock(state->mutex);
                    const auto found = state->dispatchSourceCancelHandlers.find(
                        frame.generalPurpose[0]);
                    if (found != state->dispatchSourceCancelHandlers.end()) {
                        handler = found->second;
                    }
                    const auto sourceQueue = state->dispatchSourceQueues.find(
                        frame.generalPurpose[0]);
                    if (sourceQueue != state->dispatchSourceQueues.end()) {
                        queue = sourceQueue->second;
                    }
                }
                if (handler != 0) {
                    return invokeGuestBlockNowOnQueue(
                        state, queue, blockInvokePointer(frame, handler),
                        handler);
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "dispatch_source_set_timer" ||
                symbol == "dispatch_source_set_registration_handler" ||
                symbol == "dispatch_source_set_cancel_handler_f" ||
                symbol == "dispatch_source_set_event_handler_f" ||
                symbol == "dispatch_source_merge_data" ||
                symbol == "dispatch_source_get_data") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "dispatch_data_create") {
                frame.generalPurpose[0] =
                    reinterpret_cast<uint64_t>(&state->dispatchDataEmpty);
                return core::Status::ok();
            }
            if (symbol == "dispatch_data_create_map" ||
                symbol == "dispatch_data_create_concat" ||
                symbol == "dispatch_data_create_subrange") {
                if (symbol == "dispatch_data_create_map") {
                    const uint64_t sizePointer = frame.generalPurpose[2];
                    const uint64_t bufferPointer = frame.generalPurpose[3];
                    if (sizePointer != 0 &&
                        writableGuestBytes(frame, sizePointer, 8) != nullptr) {
                        const uint64_t zero = 0;
                        std::memcpy(writableGuestBytes(frame, sizePointer, 8),
                                    &zero, 8);
                    }
                    if (bufferPointer != 0 &&
                        writableGuestBytes(frame, bufferPointer, 8) != nullptr) {
                        const uint64_t zero = 0;
                        std::memcpy(writableGuestBytes(frame, bufferPointer, 8),
                                    &zero, 8);
                    }
                }
                frame.generalPurpose[0] =
                    reinterpret_cast<uint64_t>(&state->dispatchDataEmpty);
                return core::Status::ok();
            }
            if (symbol == "dispatch_once" || symbol == "dispatch_once_f") {
                // libdispatch marks a completed predicate with ~0, which Swift's
                // Lazy<T> checks directly (comparing against -1).
                constexpr uint64_t kCompletedPredicate = ~uint64_t{0};
                const uint64_t predicate = frame.generalPurpose[0];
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
                core::Status status = core::Status::ok();
                if (symbol == "dispatch_once") {
                    const uint64_t block = frame.generalPurpose[1];
                    status = invokeGuestBlockNow(
                        state, blockInvokePointer(frame, block), block);
                } else {
                    const uint64_t context = frame.generalPurpose[1];
                    const uint64_t function = frame.generalPurpose[2];
                    uint64_t result = 0;
                    status = invokeWin32GuestFunction(
                        state, function, context, result);
                }
                if (!status) return status;
                auto* writable = writableGuestBytes(frame, predicate, sizeof(uint64_t));
                if (writable == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "dispatch_once predicate is not writable");
                }
                std::memcpy(writable, &kCompletedPredicate,
                            sizeof(kCompletedPredicate));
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
                void* cls = nullptr;
                auto status = objc::ensureWindowsHostClass(
                    "OS_os_log", "NSObject", cls);
                if (!status) return status;
                void* object = objc::createWindowsHostObject(cls);
                if (object == nullptr) {
                    return core::Status::error(
                        core::StatusCode::InternalError,
                        "OS_os_log allocation failed");
                }
                frame.generalPurpose[0] = reinterpret_cast<uint64_t>(object);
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
    if (symbol.starts_with("_xpc_")) {
        // XPC type identities and error objects are exported data. Each symbol
        // gets a stable guest-heap block; type comparisons use its address.
        guestAddress = providerGuestDataSlot(
            state, std::string("xpc-data:") + symbol, 64);
        return guestAddress != 0
            ? core::Status::ok()
            : core::Status::error(core::StatusCode::ResourceExhausted,
                                  "xpc data arena is full");
    }
    return bindWin32ProviderCall("libSystem", identity, bridge,
        [state, symbol](auto& frame) -> core::Status {
            if (symbol == "xpc_connection_create" ||
                symbol == "xpc_connection_create_mach_service" ||
                symbol == "xpc_connection_create_from_endpoint" ||
                symbol == "xpc_dictionary_create" ||
                symbol == "xpc_dictionary_create_empty" ||
                symbol == "xpc_dictionary_create_reply" ||
                symbol == "xpc_array_create" ||
                symbol == "xpc_array_create_empty" ||
                symbol == "xpc_bool_create" ||
                symbol == "xpc_int64_create" ||
                symbol == "xpc_uint64_create" ||
                symbol == "xpc_double_create" ||
                symbol == "xpc_string_create" ||
                symbol == "xpc_data_create" ||
                symbol == "xpc_data_create_with_dispatch_data" ||
                symbol == "xpc_uuid_create" ||
                symbol == "xpc_copy" ||
                symbol.starts_with("xpc_listener_create") ||
                symbol.starts_with("xpc_peer_requirement_create") ||
                symbol.starts_with("_xpc_session_create_") ||
                symbol == "_xpc_session_create_from_connection_4SWIFT") {
                frame.generalPurpose[0] = allocateDispatchToken(state);
                return core::Status::ok();
            }
            if (symbol == "xpc_get_type") {
                frame.generalPurpose[0] =
                    reinterpret_cast<uint64_t>(state->xpcErrorType.data());
                return core::Status::ok();
            }
            if (symbol == "xpc_retain") {
                return core::Status::ok();
            }
            if (symbol == "xpc_release") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "xpc_double_get_value") {
                frame.vectors[0][0] = 0;
                frame.vectors[0][1] = 0;
                return core::Status::ok();
            }
            if (symbol == "xpc_dictionary_get_string" ||
                symbol == "xpc_dictionary_get_bool" ||
                symbol == "xpc_dictionary_get_int64" ||
                symbol == "xpc_dictionary_get_uint64" ||
                symbol == "xpc_dictionary_get_value" ||
                symbol == "xpc_dictionary_get_array" ||
                symbol == "xpc_dictionary_get_dictionary" ||
                symbol == "xpc_dictionary_get_data" ||
                symbol == "xpc_dictionary_get_count" ||
                symbol == "xpc_dictionary_apply" ||
                symbol == "xpc_array_get_value" ||
                symbol == "xpc_array_get_count" ||
                symbol == "xpc_array_get_dictionary" ||
                symbol == "xpc_array_get_string" ||
                symbol == "xpc_array_apply" ||
                symbol == "xpc_data_get_bytes_ptr" ||
                symbol == "xpc_data_get_length" ||
                symbol == "xpc_bool_get_value" ||
                symbol == "xpc_int64_get_value" ||
                symbol == "xpc_uint64_get_value" ||
                symbol == "xpc_uuid_get_bytes" ||
                symbol == "xpc_copy_description" ||
                symbol == "xpc_equal" ||
                symbol == "xpc_hash" ||
                symbol == "xpc_dictionary_expects_reply" ||
                symbol == "xpc_dictionary_get_audit_token" ||
                symbol == "xpc_rich_error_can_retry" ||
                symbol == "xpc_rich_error_copy_description" ||
                symbol == "xpc_peer_requirement_match_received_message" ||
                symbol.starts_with("xpc_listener_copy_description") ||
                symbol.starts_with("xpc_listener_activate") ||
                symbol.starts_with("xpc_listener_cancel") ||
                symbol.starts_with("xpc_listener_reject_peer") ||
                symbol.starts_with("xpc_listener_set_") ||
                symbol.starts_with("_xpc_session_")) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "xpc_dictionary_set_string" ||
                symbol == "xpc_dictionary_set_value" ||
                symbol == "xpc_dictionary_set_data" ||
                symbol == "xpc_dictionary_set_connection" ||
                symbol == "xpc_dictionary_send_reply" ||
                symbol == "xpc_dictionary_send_reply_4SWIFT" ||
                symbol == "xpc_dictionary_handoff_reply" ||
                symbol == "xpc_array_set_string" ||
                symbol == "xpc_array_set_value" ||
                symbol == "xpc_array_set_connection") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }, guestAddress);
}

}  // namespace
namespace {
std::mutex gActiveProviderStateMutex;
std::weak_ptr<Win32LibSystemProviderState> gActiveProviderState;
}  // namespace
std::shared_ptr<Win32LibSystemProviderState>
makeWin32LibSystemProviderState() {
    auto state = std::make_shared<Win32LibSystemProviderState>();
    {
        std::lock_guard lock(gActiveProviderStateMutex);
        gActiveProviderState = state;
    }
    return state;
}

std::shared_ptr<Win32LibSystemProviderState>
win32LibSystemActiveProviderState() {
    std::lock_guard lock(gActiveProviderStateMutex);
    return gActiveProviderState.lock();
}

bool win32LibSystemIsDispatchObject(
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t object) noexcept {
    if (!state || object == 0) return false;
    if (isKnownDispatchObjectAddress(*state, object) ||
        isKnownDispatchSourceAddress(*state, object)) {
        return true;
    }
    std::lock_guard lock(state->mutex);
    return object >= 0x51510001ULL && object < state->nextDispatchToken;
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

std::vector<std::string> win32LibSystemImagePaths(
    const std::shared_ptr<Win32LibSystemProviderState>& state) {
    std::vector<std::string> paths;
    if (!state) return paths;
    Win32GuestDynamicLoader loader;
    if (!state->dynamicLinker.snapshot(loader)) return paths;
    if (!loader.imageCount || !loader.imagePath) return paths;
    const size_t count = loader.imageCount();
    paths.reserve(count);
    for (size_t index = 0; index < count; ++index) {
        std::string path;
        if (loader.imagePath(index, path)) paths.push_back(std::move(path));
    }
    return paths;
}

void configureWin32LibSystemProcessInfo(
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    int* argumentCount, const char*** argumentValues, char** environment,
    const char* programName, const char* executablePath,
    const void* machHeader) noexcept {
    if (!state) return;
    std::lock_guard lock(state->mutex);
    state->argumentCountAddress = reinterpret_cast<uint64_t>(argumentCount);
    state->argumentValuesAddress = reinterpret_cast<uint64_t>(argumentValues);
    state->environValue = environment;
    state->programNameValue = programName;
    state->executablePathValue = executablePath;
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

namespace {

constexpr size_t kBlockLayoutHeaderSize = 32;
constexpr uint64_t kBlockMaxGuestSize = 64ULL * 1024ULL * 1024ULL;
constexpr uint32_t kBlockHasCopyDispose = 1U << 25U;
constexpr uint32_t kBlockIsGlobal = 1U << 28U;

struct GuestBlockHeader {
    uint64_t isa = 0;
    int32_t flags = 0;
    int32_t reserved = 0;
    uint64_t invoke = 0;
    uint64_t descriptor = 0;
};
static_assert(sizeof(GuestBlockHeader) == kBlockLayoutHeaderSize);

bool readGuestRange(const exec::AArch64GuestServiceCallFrame& frame,
                    uint64_t address, void* destination, size_t size) {
    auto* output = static_cast<uint8_t*>(destination);
    size_t copied = 0;
    while (copied < size) {
        const uint8_t* chunk = nullptr;
        size_t chunkSize = 0;
        if (!nextReadableGuestChunk(frame, address + copied, size - copied,
                                    chunk, chunkSize) ||
            chunk == nullptr || chunkSize == 0) {
            return false;
        }
        std::memcpy(output + copied, chunk, chunkSize);
        copied += chunkSize;
    }
    return true;
}

struct GuestBlockClasses {
    uint64_t stack = 0;
    uint64_t malloced = 0;
    uint64_t global = 0;
};

bool guestBlockClasses(GuestBlockClasses& classes) {
    const auto stack =
        objc::windowsHostBlockClassStorage("_NSConcreteStackBlock");
    const auto malloced =
        objc::windowsHostBlockClassStorage("_NSConcreteMallocBlock");
    const auto global =
        objc::windowsHostBlockClassStorage("_NSConcreteGlobalBlock");
    if (!stack || !malloced || !global) return false;
    classes = {*stack, *malloced, *global};
    return true;
}

bool readGuestBlockHeader(const exec::AArch64GuestServiceCallFrame& frame,
                          uint64_t block, GuestBlockHeader& header) {
    uint8_t bytes[kBlockLayoutHeaderSize]{};
    if (!readGuestRange(frame, block, bytes, sizeof(bytes))) return false;
    std::memcpy(&header, bytes, sizeof(header));
    return true;
}

bool readGuestBlockDescriptor(const exec::AArch64GuestServiceCallFrame& frame,
                              uint64_t descriptor, bool copyDispose,
                              uint64_t& size, uint64_t& copyHelper,
                              uint64_t& disposeHelper) {
    size = 0;
    copyHelper = 0;
    disposeHelper = 0;
    if (descriptor == 0) return false;
    uint8_t bytes[32]{};
    const size_t needed = copyDispose ? 32U : 16U;
    if (!readGuestRange(frame, descriptor, bytes, needed)) return false;
    std::memcpy(&size, bytes + 8, sizeof(size));
    if (copyDispose) {
        std::memcpy(&copyHelper, bytes + 16, sizeof(copyHelper));
        std::memcpy(&disposeHelper, bytes + 24, sizeof(disposeHelper));
    }
    return size >= kBlockLayoutHeaderSize && size <= kBlockMaxGuestSize;
}

}  // namespace

core::Status win32LibSystemCopyGuestBlock(
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t block,
    uint64_t& result) {
    result = 0;
    if (block == 0) return core::Status::ok();
    if (!state) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "libSystem provider state is unavailable");
    }
    GuestBlockClasses classes;
    if (!guestBlockClasses(classes)) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "libobjc2 concrete Block classes are unavailable");
    }
    GuestBlockHeader header;
    if (!readGuestBlockHeader(frame, block, header)) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "_Block_copy source block is outside guest memory");
    }
    if (header.isa == classes.global ||
        (static_cast<uint32_t>(header.flags) & kBlockIsGlobal) != 0U) {
        result = block;
        return core::Status::ok();
    }
    if (header.isa == classes.malloced) {
        auto* reserved = writableGuestBytes(frame, block + 12, sizeof(int32_t));
        if (reserved == nullptr) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "_Block_copy reference count is not writable");
        }
        std::atomic_ref<int32_t> count(*reinterpret_cast<int32_t*>(reserved));
        count.fetch_add(1, std::memory_order_relaxed);
        result = block;
        return core::Status::ok();
    }
    if (header.isa != classes.stack) {
        result = block;
        return core::Status::ok();
    }
    const bool copyDispose =
        (static_cast<uint32_t>(header.flags) & kBlockHasCopyDispose) != 0U;
    uint64_t size = 0;
    uint64_t copyHelper = 0;
    uint64_t disposeHelper = 0;
    if (!readGuestBlockDescriptor(frame, header.descriptor, copyDispose,
                                  size, copyHelper, disposeHelper)) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "_Block_copy block descriptor is invalid");
    }
    const uint64_t destination =
        win32LibSystemAllocateGuestMemory(state, static_cast<size_t>(size), 16);
    if (destination == 0) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "_Block_copy guest allocation failed");
    }
    auto* output = writableGuestBytes(frame, destination, static_cast<size_t>(size));
    if (output == nullptr) {
        (void)win32LibSystemReleaseGuestMemory(state, destination);
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "_Block_copy destination block is not writable");
    }
    if (!readGuestRange(frame, block, output, static_cast<size_t>(size))) {
        (void)win32LibSystemReleaseGuestMemory(state, destination);
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "_Block_copy source block is not readable");
    }
    uint64_t destinationClass = classes.malloced;
    int32_t initialReserved = 1;
    std::memcpy(output, &destinationClass, sizeof(destinationClass));
    std::memcpy(output + 12, &initialReserved, sizeof(initialReserved));
    if (copyHelper != 0) {
        std::array<uint64_t, 8> arguments{};
        arguments[0] = destination;
        arguments[1] = block;
        uint64_t ignored = 0;
        const auto status =
            invokeWin32GuestFunctionArgs(state, copyHelper, arguments, 2, ignored);
        if (!status) {
            (void)win32LibSystemReleaseGuestMemory(state, destination);
            return status;
        }
    }
    result = destination;
    return core::Status::ok();
}

core::Status win32LibSystemReleaseGuestBlock(
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t block) {
    if (block == 0) return core::Status::ok();
    if (!state) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "libSystem provider state is unavailable");
    }
    GuestBlockClasses classes;
    if (!guestBlockClasses(classes)) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "libobjc2 concrete Block classes are unavailable");
    }
    GuestBlockHeader header;
    if (!readGuestBlockHeader(frame, block, header)) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "_Block_release block is outside guest memory");
    }
    if (header.isa == classes.global || header.isa == classes.stack ||
        (static_cast<uint32_t>(header.flags) & kBlockIsGlobal) != 0U) {
        return core::Status::ok();
    }
    if (header.isa != classes.malloced) return core::Status::ok();
    auto* reserved = writableGuestBytes(frame, block + 12, sizeof(int32_t));
    if (reserved == nullptr) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "_Block_release reference count is not writable");
    }
    std::atomic_ref<int32_t> count(*reinterpret_cast<int32_t*>(reserved));
    const int32_t previous = count.fetch_sub(1, std::memory_order_acq_rel);
    if (previous <= 1) {
        if (previous <= 0) return core::Status::ok();
        const bool copyDispose =
            (static_cast<uint32_t>(header.flags) & kBlockHasCopyDispose) != 0U;
        uint64_t size = 0;
        uint64_t copyHelper = 0;
        uint64_t disposeHelper = 0;
        if (readGuestBlockDescriptor(frame, header.descriptor, copyDispose,
                                     size, copyHelper, disposeHelper) &&
            disposeHelper != 0) {
            std::array<uint64_t, 8> arguments{};
            arguments[0] = block;
            uint64_t ignored = 0;
            const auto status = invokeWin32GuestFunctionArgs(
                state, disposeHelper, arguments, 1, ignored);
            if (!status) {
                (void)win32LibSystemReleaseGuestMemory(state, block);
                return status;
            }
        }
        (void)win32LibSystemReleaseGuestMemory(state, block);
    }
    return core::Status::ok();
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

core::Status win32LibSystemOpenGuestImage(
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    exec::AArch64GuestServiceCallFrame& frame, uint64_t callerAddress,
    std::string_view path, uint64_t mode, uint64_t& handle) {
    handle = 0;
    if (!state) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "libSystem provider state is unavailable");
    }
    Win32GuestDynamicLoader loader;
    auto status = state->dynamicLinker.snapshot(loader);
    if (!status) return status;
    if (!loader.open) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "dynamic guest loader is unavailable");
    }
    return loader.open(frame, callerAddress, path, mode, handle);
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
        } else if (symbol == "pthread_attr_setscope") {
            // Only PTHREAD_SCOPE_SYSTEM is supported by Darwin; the Win32 host
            // has no thread-scope distinction, so accept the attribute.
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
    const std::string symbol(bareSymbol(identity));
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
            } else if (symbol == "strtoul_l" || symbol == "strtoumax" ||
                       symbol == "strtoull" || symbol == "strtoull_l") {
                const unsigned long long value =
                    std::strtoull(text.c_str(), &end, base);
                frame.generalPurpose[0] = static_cast<uint64_t>(value);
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
    std::string symbol(bareSymbol(identity));
    if (symbol.ends_with("$DARWIN_EXTSN"))
        symbol.erase(symbol.size() - 13);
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

// Apple's arm64 ABI passes variadic arguments on the caller stack and uses
// a plain pointer as va_list. Formatting guest diagnostics through that
// layout keeps fatalError/assert messages visible on the host.
struct GuestVarArgCursor {
    const exec::AArch64GuestServiceCallFrame& frame;
    uint64_t cursor = 0;
    bool valid = true;

    bool readSlot(uint64_t& out) {
        if (!valid) return false;
        const auto* bytes = readableGuestBytes(frame, cursor, sizeof(uint64_t));
        if (bytes == nullptr) {
            valid = false;
            return false;
        }
        std::memcpy(&out, bytes, sizeof(out));
        cursor += sizeof(uint64_t);
        return true;
    }
};

template <typename T>
bool appendHostFormatted(std::string& out, const std::string& spec, T value) {
    std::vector<char> buffer(256);
    for (;;) {
        const int written =
            std::snprintf(buffer.data(), buffer.size(), spec.c_str(), value);
        if (written < 0) return false;
        if (static_cast<size_t>(written) < buffer.size()) {
            out.append(buffer.data(), static_cast<size_t>(written));
            return true;
        }
        if (static_cast<size_t>(written) > (4U << 20)) return false;
        buffer.resize(static_cast<size_t>(written) + 1U);
    }
}

core::Status formatGuestVarArgs(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t formatAddress,
    uint64_t vaListAddress, std::string& out) {
    std::string format;
    auto status = readGuestCString(frame, formatAddress, format, "printf format");
    if (!status) return status;
    GuestVarArgCursor args{frame, vaListAddress, true};
    out.clear();
    constexpr size_t kMaxFormattedOutput = 4U << 20;
    constexpr int kMaxWidthOrPrecision = 1 << 20;

    auto appendText = [&](std::string_view text) -> bool {
        if (out.size() + text.size() > kMaxFormattedOutput) return false;
        out.append(text);
        return true;
    };
    auto appendFormat = [&](const std::string& flags, int width, int precision,
                            std::string_view length, char conversion) {
        std::string spec("%");
        spec += flags;
        if (width >= 0) spec += std::to_string(width);
        if (precision >= 0) {
            spec += '.';
            spec += std::to_string(precision);
        }
        spec += length;
        spec.push_back(conversion);
        return spec;
    };
    auto readSignedSlot = [&](uint64_t& raw, int lengthClass) -> int64_t {
        if (lengthClass == 1) return static_cast<int8_t>(raw & 0xffU);
        if (lengthClass == 2) return static_cast<int16_t>(raw & 0xffffU);
        if (lengthClass == 0) return static_cast<int32_t>(raw & 0xffffffffU);
        return static_cast<int64_t>(raw);
    };
    auto readUnsignedSlot = [&](uint64_t raw, int lengthClass) -> uint64_t {
        if (lengthClass == 1) return raw & 0xffU;
        if (lengthClass == 2) return raw & 0xffffU;
        if (lengthClass == 0) return raw & 0xffffffffU;
        return raw;
    };

    for (size_t index = 0; index < format.size();) {
        if (format[index] != '%') {
            if (!appendText(std::string_view(format).substr(index, 1))) {
                return core::Status::error(core::StatusCode::ResourceExhausted,
                                           "formatted guest output is too large");
            }
            ++index;
            continue;
        }
        const size_t conversionStart = index++;
        if (index >= format.size()) {
            if (!appendText("%")) {
                return core::Status::error(core::StatusCode::ResourceExhausted,
                                           "formatted guest output is too large");
            }
            break;
        }
        if (format[index] == '%') {
            if (!appendText("%")) {
                return core::Status::error(core::StatusCode::ResourceExhausted,
                                           "formatted guest output is too large");
            }
            ++index;
            continue;
        }

        std::string flags;
        while (index < format.size() &&
               (format[index] == '-' || format[index] == '+' ||
                format[index] == ' ' || format[index] == '#' ||
                format[index] == '0' || format[index] == '\'')) {
            if (format[index] != '\'') flags.push_back(format[index]);
            ++index;
        }

        int width = -1;
        if (index < format.size() && format[index] == '*') {
            uint64_t raw = 0;
            if (!args.readSlot(raw)) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "printf width argument is unreadable");
            }
            int value = static_cast<int32_t>(raw & 0xffffffffU);
            if (value < 0) {
                if (flags.find('-') == std::string::npos) flags.push_back('-');
                value = value == INT_MIN ? kMaxWidthOrPrecision : -value;
            }
            width = std::min(value, kMaxWidthOrPrecision);
            ++index;
        } else {
            long long parsed = 0;
            bool any = false;
            while (index < format.size() &&
                   std::isdigit(static_cast<unsigned char>(format[index]))) {
                any = true;
                parsed = std::min<long long>(
                    parsed * 10 + (format[index] - '0'), kMaxWidthOrPrecision);
                ++index;
            }
            if (any) width = static_cast<int>(parsed);
        }

        int precision = -1;
        if (index < format.size() && format[index] == '.') {
            ++index;
            precision = 0;
            if (index < format.size() && format[index] == '*') {
                uint64_t raw = 0;
                if (!args.readSlot(raw)) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "printf precision argument is unreadable");
                }
                const int value = static_cast<int32_t>(raw & 0xffffffffU);
                precision = value < 0 ? -1
                                      : std::min(value, kMaxWidthOrPrecision);
                ++index;
            } else {
                long long parsed = 0;
                while (index < format.size() &&
                       std::isdigit(static_cast<unsigned char>(format[index]))) {
                    parsed = std::min<long long>(
                        parsed * 10 + (format[index] - '0'), kMaxWidthOrPrecision);
                    ++index;
                }
                precision = static_cast<int>(parsed);
            }
        }

        enum class LengthKind { None, HH, H, L, LL, J, Z, T, BigL };
        LengthKind lengthKind = LengthKind::None;
        if (index < format.size()) {
            if (format[index] == 'h') {
                lengthKind = LengthKind::H;
                ++index;
                if (index < format.size() && format[index] == 'h') {
                    lengthKind = LengthKind::HH;
                    ++index;
                }
            } else if (format[index] == 'l') {
                lengthKind = LengthKind::L;
                ++index;
                if (index < format.size() && format[index] == 'l') {
                    lengthKind = LengthKind::LL;
                    ++index;
                }
            } else if (format[index] == 'j') {
                lengthKind = LengthKind::J;
                ++index;
            } else if (format[index] == 'z') {
                lengthKind = LengthKind::Z;
                ++index;
            } else if (format[index] == 't') {
                lengthKind = LengthKind::T;
                ++index;
            } else if (format[index] == 'L') {
                lengthKind = LengthKind::BigL;
                ++index;
            }
        }
        if (index >= format.size()) {
            if (!appendText(std::string_view(format).substr(conversionStart))) {
                return core::Status::error(core::StatusCode::ResourceExhausted,
                                           "formatted guest output is too large");
            }
            break;
        }
        const char conversion = format[index++];
        const int lengthClass =
            lengthKind == LengthKind::HH ? 1
            : lengthKind == LengthKind::H ? 2
            : (lengthKind == LengthKind::None || lengthKind == LengthKind::L)
                ? 0
                : 3;
        const bool wideInteger = lengthKind == LengthKind::L ||
                                 lengthKind == LengthKind::LL ||
                                 lengthKind == LengthKind::J ||
                                 lengthKind == LengthKind::Z ||
                                 lengthKind == LengthKind::T;

        if (conversion == '%') {
            if (!appendText("%")) {
                return core::Status::error(core::StatusCode::ResourceExhausted,
                                           "formatted guest output is too large");
            }
            continue;
        }

        if (conversion == 'd' || conversion == 'i') {
            uint64_t raw = 0;
            if (!args.readSlot(raw)) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "printf integer argument is unreadable");
            }
            const int64_t value =
                readSignedSlot(raw, wideInteger ? 3 : lengthClass);
            const std::string spec =
                appendFormat(flags, width, precision, "ll", conversion);
            if (!appendHostFormatted(out, spec, static_cast<long long>(value))) {
                return core::Status::error(core::StatusCode::ResourceExhausted,
                                           "formatted guest output is too large");
            }
            continue;
        }
        if (conversion == 'u' || conversion == 'o' || conversion == 'x' ||
            conversion == 'X') {
            uint64_t raw = 0;
            if (!args.readSlot(raw)) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "printf integer argument is unreadable");
            }
            const uint64_t value = readUnsignedSlot(
                raw, wideInteger ? 3 : lengthClass);
            const std::string spec =
                appendFormat(flags, width, precision, "ll", conversion);
            if (!appendHostFormatted(out, spec,
                                     static_cast<unsigned long long>(value))) {
                return core::Status::error(core::StatusCode::ResourceExhausted,
                                           "formatted guest output is too large");
            }
            continue;
        }
        if (conversion == 'c') {
            uint64_t raw = 0;
            if (!args.readSlot(raw)) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "printf character argument is unreadable");
            }
            const std::string spec =
                appendFormat(flags, width, precision, "", 'c');
            if (!appendHostFormatted(out, spec,
                                     static_cast<int>(raw & 0xffU))) {
                return core::Status::error(core::StatusCode::ResourceExhausted,
                                           "formatted guest output is too large");
            }
            continue;
        }
        if (conversion == 's') {
            uint64_t pointer = 0;
            if (!args.readSlot(pointer)) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "printf string argument is unreadable");
            }
            std::string text;
            if (pointer == 0) {
                text = "(null)";
            } else {
                auto stringStatus =
                    readGuestCString(frame, pointer, text, "printf %s argument");
                if (!stringStatus) return stringStatus;
            }
            const std::string spec =
                appendFormat(flags, width, precision, "", 's');
            if (!appendHostFormatted(out, spec, text.c_str())) {
                return core::Status::error(core::StatusCode::ResourceExhausted,
                                           "formatted guest output is too large");
            }
            continue;
        }
        if (conversion == 'p') {
            uint64_t pointer = 0;
            if (!args.readSlot(pointer)) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "printf pointer argument is unreadable");
            }
            char digits[32];
            if (pointer == 0) {
                std::strcpy(digits, "0x0");
            } else {
                std::snprintf(digits, sizeof(digits), "0x%llx",
                              static_cast<unsigned long long>(pointer));
            }
            const std::string spec =
                appendFormat(flags, width, precision, "", 's');
            if (!appendHostFormatted(out, spec, digits)) {
                return core::Status::error(core::StatusCode::ResourceExhausted,
                                           "formatted guest output is too large");
            }
            continue;
        }
        if (conversion == 'f' || conversion == 'F' || conversion == 'e' ||
            conversion == 'E' || conversion == 'g' || conversion == 'G' ||
            conversion == 'a' || conversion == 'A') {
            uint64_t raw = 0;
            if (!args.readSlot(raw)) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "printf floating argument is unreadable");
            }
            double value = 0.0;
            std::memcpy(&value, &raw, sizeof(value));
            const std::string spec =
                appendFormat(flags, width, precision, "", conversion);
            if (!appendHostFormatted(out, spec, value)) {
                return core::Status::error(core::StatusCode::ResourceExhausted,
                                           "formatted guest output is too large");
            }
            continue;
        }
        if (conversion == 'n') {
            uint64_t pointer = 0;
            if (!args.readSlot(pointer)) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "printf count argument is unreadable");
            }
            if (pointer != 0) {
                const uint64_t count = out.size();
                uint64_t narrow = count;
                if (lengthClass == 1) narrow = count & 0xffU;
                else if (lengthClass == 2) narrow = count & 0xffffU;
                else if (!wideInteger) narrow = count & 0xffffffffU;
                const size_t bytes = lengthClass == 1 ? 1
                                   : lengthClass == 2 ? 2
                                   : wideInteger ? 8 : 4;
                auto writeStatus = writeGuestValue(
                    frame, pointer, &narrow, bytes, "printf %n destination");
                if (!writeStatus) return writeStatus;
            }
            continue;
        }
        if (!appendText(std::string_view(format).substr(
                conversionStart, index - conversionStart))) {
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "formatted guest output is too large");
        }
    }
    return core::Status::ok();
}

std::string darwinSlashes(std::string path) {
    for (char& ch : path) {
        if (ch == '\\') ch = '/';
    }
    return path;
}

std::string darwinAbsolutePathFromHost(std::string path) {
    path = darwinSlashes(std::move(path));
    if (path.rfind("//?/", 0) == 0) path.erase(0, 4);
    if (path.size() >= 3 &&
        ((path[0] >= 'A' && path[0] <= 'Z') ||
         (path[0] >= 'a' && path[0] <= 'z')) &&
        path[1] == ':' && path[2] == '/') {
        path.insert(path.begin(), '/');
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
            if (symbol == "atof") {
                std::string text;
                auto status = readGuestCString(frame, frame.generalPurpose[0],
                                               text, "atof input");
                if (!status) return status;
                const double value = std::strtod(text.c_str(), nullptr);
                std::memcpy(frame.vectors[0].data(), &value, sizeof(value));
                frame.vectors[0][1] = 0;
                return core::Status::ok();
            }
            if (symbol == "atoll") {
                std::string text;
                auto status = readGuestCString(frame, frame.generalPurpose[0],
                                               text, "atoll input");
                if (!status) return status;
                frame.generalPurpose[0] = static_cast<uint64_t>(
                    static_cast<int64_t>(std::strtoll(text.c_str(), nullptr, 10)));
                return core::Status::ok();
            }
            if (symbol == "dirname_r") {
                const uint64_t pathAddress = frame.generalPurpose[0];
                const uint64_t bufferAddress = frame.generalPurpose[1];
                if (pathAddress == 0 || bufferAddress == 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                std::string path;
                auto status = readGuestCString(frame, pathAddress, path,
                                               "dirname_r path");
                if (!status) return status;
                std::string result = ".";
                if (!path.empty()) {
                    while (path.size() > 1 && path.back() == '/')
                        path.pop_back();
                    const auto slash = path.find_last_of('/');
                    if (slash == std::string::npos) result = ".";
                    else if (slash == 0) result = "/";
                    else result = path.substr(0, slash);
                }
                auto* out = writableGuestBytes(frame, bufferAddress,
                                               result.size() + 1);
                if (out == nullptr) {
                    return core::Status::error(
                        core::StatusCode::InvalidFormat,
                        "dirname_r output is not writable");
                }
                std::memcpy(out, result.data(), result.size());
                out[result.size()] = '\0';
                frame.generalPurpose[0] = bufferAddress;
                return core::Status::ok();
            }
            if (symbol == "fsctl" || symbol == "mincore" ||
                symbol == "utime" || symbol == "guarded_open_np" ||
                symbol == "guarded_close_np") {
                setDarwinErrno(state, symbol == "fsctl" ? kDarwinENOTSUP
                                                        : kDarwinENOSYS);
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol == "dyld_process_is_restricted" ||
                symbol == "_dispatch_is_fork_of_multithreaded_parent") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "_dispatch_is_multithreaded") {
                frame.generalPurpose[0] = 1;
                return core::Status::ok();
            }
            if (symbol == "malloc_create_zone") {
                frame.generalPurpose[0] = reinterpret_cast<uint64_t>(
                    &state->mallocDefaultZone);
                return core::Status::ok();
            }
            if (symbol == "malloc_set_zone_name" || symbol == "srandomdev") {
                if (symbol == "srandomdev") std::srand(static_cast<unsigned>(
                    std::time(nullptr)));
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "malloc_type_zone_malloc") {
                const size_t size = static_cast<size_t>(frame.generalPurpose[1]);
                frame.generalPurpose[0] =
                    state->primitives.allocateGuestMemory(size == 0 ? 1 : size);
                return core::Status::ok();
            }
            if (symbol == "malloc_type_zone_realloc") {
                const uint64_t address = frame.generalPurpose[1];
                const size_t size = static_cast<size_t>(frame.generalPurpose[2]);
                if (address == 0) {
                    frame.generalPurpose[0] =
                        state->primitives.allocateGuestMemory(size == 0 ? 1 : size);
                } else {
                    frame.generalPurpose[0] =
                        state->primitives.reallocateGuestMemory(address, size);
                }
                return core::Status::ok();
            }
            if (symbol == "malloc_zone_free") {
                (void)state->primitives.releaseGuestMemory(frame.generalPurpose[1]);
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "os_unfair_recursive_lock_trylock") {
                const uint64_t address = frame.generalPurpose[0];
                bool locked = false;
                if (address != 0) {
                    std::shared_ptr<std::recursive_mutex> mutex;
                    {
                        std::lock_guard guard(state->mutex);
                        auto& slot = state->unfairRecursiveLocks[address];
                        if (!slot) slot = std::make_shared<std::recursive_mutex>();
                        mutex = slot;
                    }
                    locked = mutex->try_lock();
                }
                frame.generalPurpose[0] = locked ? 1U : 0U;
                return core::Status::ok();
            }
            if (symbol == "vm_purgable_control") {
                frame.generalPurpose[0] = 5;  // KERN_FAILURE
                return core::Status::ok();
            }
            if (symbol == "feclearexcept" || symbol == "fetestexcept") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "frexp") {
                double x = 0.0;
                std::memcpy(&x, &frame.vectors[0][0], sizeof(x));
                int exponent = 0;
                const double result = std::frexp(x, &exponent);
                if (frame.generalPurpose[0] != 0) {
                    auto* out = writableGuestBytes(frame,
                                                   frame.generalPurpose[0],
                                                   sizeof(exponent));
                    if (out == nullptr) {
                        return core::Status::error(
                            core::StatusCode::InvalidFormat,
                            "frexp exponent output is not writable");
                    }
                    std::memcpy(out, &exponent, sizeof(exponent));
                }
                std::memcpy(&frame.vectors[0][0], &result, sizeof(result));
                frame.vectors[0][1] = 0;
                return core::Status::ok();
            }
            if (symbol == "ldexp") {
                double x = 0.0;
                std::memcpy(&x, &frame.vectors[0][0], sizeof(x));
                const double result = std::ldexp(
                    x, static_cast<int>(static_cast<int32_t>(
                           frame.generalPurpose[0])));
                std::memcpy(&frame.vectors[0][0], &result, sizeof(result));
                frame.vectors[0][1] = 0;
                return core::Status::ok();
            }
            if (symbol == "getentropy") {
                const uint64_t buffer = frame.generalPurpose[0];
                const size_t count = static_cast<size_t>(frame.generalPurpose[1]);
                if (count != 0) {
                    auto* out = writableGuestBytes(frame, buffer, count);
                    if (out == nullptr) {
                        return core::Status::error(
                            core::StatusCode::InvalidFormat,
                            "getentropy buffer is not writable");
                    }
                    for (size_t index = 0; index < count; ++index)
                        out[index] = static_cast<uint8_t>(std::rand() & 0xFF);
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "imaxabs") {
                const int64_t value = static_cast<int64_t>(frame.generalPurpose[0]);
                frame.generalPurpose[0] = static_cast<uint64_t>(
                    value < 0 ? -value : value);
                return core::Status::ok();
            }
            if (symbol == "getpriority" || symbol == "getsid" ||
                symbol == "setsid" || symbol == "wait4" ||
                symbol == "futimens") {
                setDarwinErrno(state, kDarwinENOSYS);
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol == "sched_yield" || symbol == "_tlv_atexit" ||
                symbol == "kdebug_trace_string" || symbol == "strptime" ||
                symbol == "res_9_ndestroy" ||
                symbol == "pthread_condattr_init" ||
                symbol == "pthread_getschedparam" ||
                symbol == "pthread_set_qos_class_self_np") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "res_9_getservers") {
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol == "gmtime") {
                const uint64_t timeAddress = frame.generalPurpose[0];
                if (timeAddress == 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const auto* timeBytes =
                    readableGuestBytes(frame, timeAddress, sizeof(int64_t));
                if (timeBytes == nullptr) {
                    return core::Status::error(
                        core::StatusCode::InvalidFormat,
                        "gmtime time_t input is unreadable");
                }
                int64_t seconds = 0;
                std::memcpy(&seconds, timeBytes, sizeof(seconds));
                __time64_t hostTime = static_cast<__time64_t>(seconds);
                struct tm host{};
                if (_gmtime64_s(&host, &hostTime) != 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const uint64_t slot =
                    providerGuestDataSlot(state, "gmtime_result_tm", 64);
                if (slot == 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                auto* out = reinterpret_cast<uint8_t*>(slot);
                std::memset(out, 0, 64);
                auto put32 = [&](size_t offset, int value) {
                    const int32_t narrow = static_cast<int32_t>(value);
                    std::memcpy(out + offset, &narrow, sizeof(narrow));
                };
                put32(0, host.tm_sec);
                put32(4, host.tm_min);
                put32(8, host.tm_hour);
                put32(12, host.tm_mday);
                put32(16, host.tm_mon);
                put32(20, host.tm_year);
                put32(24, host.tm_wday);
                put32(28, host.tm_yday);
                put32(32, host.tm_isdst);
                frame.generalPurpose[0] = slot;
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
            if (symbol == "glob" || symbol == "globfree") {
                if (symbol == "globfree") {
                    const uint64_t globPointer = frame.generalPurpose[0];
                    if (globPointer != 0) {
                        auto* globBytes = writableGuestBytes(frame, globPointer, 88);
                        if (globBytes != nullptr) {
                            uint64_t pathCount = 0;
                            uint64_t offsets = 0;
                            uint64_t pathVector = 0;
                            std::memcpy(&pathCount, globBytes, 8);
                            std::memcpy(&offsets, globBytes + 16, 8);
                            std::memcpy(&pathVector, globBytes + 32, 8);
                            if (pathVector != 0) {
                                const uint64_t stride = (offsets + pathCount) * 8;
                                const auto* pointers = readableGuestBytes(
                                    frame, pathVector, stride == 0 ? 8 : stride);
                                if (pointers != nullptr) {
                                    for (uint64_t index = 0; index < pathCount; ++index) {
                                        uint64_t value = 0;
                                        std::memcpy(&value, pointers + (offsets + index) * 8, 8);
                                        if (value != 0) {
                                            state->primitives.releaseGuestMemory(value);
                                        }
                                    }
                                }
                                state->primitives.releaseGuestMemory(pathVector);
                            }
                            std::memset(globBytes, 0, 88);
                        }
                    }
                    return core::Status::ok();
                }
                std::string pattern;
                auto status = readGuestCString(frame, frame.generalPurpose[0], pattern,
                                               "glob pattern");
                if (!status) return status;
                const uint32_t flags = static_cast<uint32_t>(frame.generalPurpose[1]);
                const uint64_t globPointer = frame.generalPurpose[3];
                constexpr int kGlobAppend = 1;
                constexpr int kGlobDoOffs = 2;
                constexpr int kGlobMark = 8;
                constexpr int kGlobNoCheck = 16;
                constexpr int kGlobNoSort = 32;
                constexpr int kGlobNoMatch = -3;
                constexpr int kGlobNoSpace = -1;
                auto* globBytes = globPointer == 0 ? nullptr
                    : writableGuestBytes(frame, globPointer, 88);
                if (globBytes == nullptr) {
                    frame.generalPurpose[0] = kGlobNoSpace;
                    return core::Status::ok();
                }
                std::vector<std::string> matches;
                auto hasWildcard = [](std::string_view component) {
                    return component.find_first_of("*?[") != std::string_view::npos;
                };
                auto lowerAscii = [](char ch) {
                    return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch + 32) : ch;
                };
                auto matchComponent = [&](std::string_view patternPart,
                                          std::string_view name) {
                    std::function<bool(size_t, size_t)> matchAt =
                        [&](size_t patternIndex, size_t nameIndex) -> bool {
                        while (patternIndex < patternPart.size()) {
                            const char token = patternPart[patternIndex];
                            if (token == '*') {
                                while (patternIndex + 1 < patternPart.size() &&
                                       patternPart[patternIndex + 1] == '*') ++patternIndex;
                                if (patternIndex + 1 == patternPart.size()) return true;
                                for (size_t next = nameIndex; next <= name.size(); ++next) {
                                    if (matchAt(patternIndex + 1, next)) return true;
                                }
                                return false;
                            }
                            if (nameIndex >= name.size()) return false;
                            if (token == '?') {
                                ++patternIndex; ++nameIndex; continue;
                            }
                            if (token == '[') {
                                const size_t close = patternPart.find(']', patternIndex + 1);
                                if (close == std::string_view::npos) {
                                    if (lowerAscii(name[nameIndex]) != lowerAscii('['))
                                        return false;
                                    ++patternIndex; ++nameIndex; continue;
                                }
                                bool negate = false;
                                size_t cursor = patternIndex + 1;
                                if (cursor < close && (patternPart[cursor] == '!' ||
                                                       patternPart[cursor] == '^')) {
                                    negate = true; ++cursor;
                                }
                                bool matched = false;
                                const char target = lowerAscii(name[nameIndex]);
                                while (cursor < close) {
                                    const char first = lowerAscii(patternPart[cursor]);
                                    if (cursor + 2 < close && patternPart[cursor + 1] == '-') {
                                        const char last = lowerAscii(patternPart[cursor + 2]);
                                        if (target >= first && target <= last) matched = true;
                                        cursor += 3; continue;
                                    }
                                    if (target == first) matched = true;
                                    ++cursor;
                                }
                                if (matched == negate) return false;
                                patternIndex = close + 1; ++nameIndex; continue;
                            }
                            if (lowerAscii(name[nameIndex]) != lowerAscii(token))
                                return false;
                            ++patternIndex; ++nameIndex;
                        }
                        return nameIndex == name.size();
                    };
                    return matchAt(0, 0);
                };
                std::vector<std::string> components;
                const bool absolute = !pattern.empty() && pattern[0] == '/';
                {
                    size_t start = absolute ? 1 : 0;
                    while (start <= pattern.size()) {
                        const size_t slash = pattern.find('/', start);
                        const size_t end = slash == std::string::npos
                            ? pattern.size() : slash;
                        if (end > start)
                            components.emplace_back(pattern.substr(start, end - start));
                        if (slash == std::string::npos) break;
                        start = slash + 1;
                    }
                }
                const bool onlyDirectories =
                    !pattern.empty() && pattern.back() == '/';
                std::function<void(size_t, const std::string&)> expand =
                    [&](size_t index, const std::string& prefix) {
                    if (index >= components.size()) return;
                    const std::string& component = components[index];
                    const bool last = index + 1 == components.size();
                    auto accept = [&](bool isDirectory, const std::string& fullPath) {
                        if (last) {
                            if (onlyDirectories && !isDirectory) return;
                            matches.push_back(fullPath);
                        } else if (isDirectory) {
                            expand(index + 1, fullPath);
                        }
                    };
                    if (!hasWildcard(component)) {
                        const std::string full = prefix.empty() ? component
                            : prefix == "/" ? "/" + component
                                            : prefix + "/" + component;
                        const DWORD attributes = GetFileAttributesA(full.c_str());
                        if (attributes == INVALID_FILE_ATTRIBUTES) return;
                        accept((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0, full);
                        return;
                    }
                    const std::string directory = prefix.empty() ? "."
                        : prefix == "/" ? "/" : prefix;
                    std::string search = directory;
                    if (!search.empty() && search.back() != '/' &&
                        search.back() != '\\') search.push_back('/');
                    search += component;
                    WIN32_FIND_DATAA data{};
                    HANDLE handle = FindFirstFileA(search.c_str(), &data);
                    if (handle == INVALID_HANDLE_VALUE) return;
                    do {
                        const std::string name(data.cFileName);
                        if (name == "." || name == "..") continue;
                        if (!matchComponent(component, name)) continue;
                        const bool isDirectory =
                            (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                        const std::string full = prefix.empty() ? name
                            : prefix == "/" ? "/" + name : prefix + "/" + name;
                        accept(isDirectory, full);
                    } while (FindNextFileA(handle, &data));
                    FindClose(handle);
                };
                expand(0, absolute ? "/" : "");
                if (matches.empty() && (flags & kGlobNoCheck) != 0) {
                    matches.push_back(pattern);
                }
                if (!matches.empty() && (flags & kGlobNoSort) == 0) {
                    std::sort(matches.begin(), matches.end());
                }
                if ((flags & kGlobMark) != 0) {
                    for (auto& match : matches) {
                        const DWORD attributes = GetFileAttributesA(match.c_str());
                        if (attributes != INVALID_FILE_ATTRIBUTES &&
                            (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 &&
                            (match.empty() || match.back() != '/')) {
                            match.push_back('/');
                        }
                    }
                }
                uint64_t existingCount = 0;
                uint64_t offsets = 0;
                uint64_t existingVector = 0;
                std::vector<uint64_t> existingPointers;
                if ((flags & kGlobAppend) != 0) {
                    std::memcpy(&existingCount, globBytes, 8);
                    std::memcpy(&offsets, globBytes + 16, 8);
                    std::memcpy(&existingVector, globBytes + 32, 8);
                    if (existingVector != 0 && existingCount != 0) {
                        const auto* pointers = readableGuestBytes(
                            frame, existingVector, (offsets + existingCount) * 8);
                        if (pointers != nullptr) {
                            for (uint64_t index = 0; index < existingCount; ++index) {
                                uint64_t value = 0;
                                std::memcpy(&value, pointers + (offsets + index) * 8, 8);
                                existingPointers.push_back(value);
                            }
                        }
                    }
                    if ((flags & kGlobDoOffs) == 0) offsets = 0;
                } else {
                    offsets = (flags & kGlobDoOffs) != 0 ? frame.generalPurpose[2] : 0;
                }
                const size_t totalCount = existingPointers.size() + matches.size();
                if (totalCount == 0) {
                    if (existingVector != 0) {
                        state->primitives.releaseGuestMemory(existingVector);
                    }
                    std::memset(globBytes, 0, 88);
                    frame.generalPurpose[0] = kGlobNoMatch;
                    return core::Status::ok();
                }
                const size_t pointerBytes = (offsets + totalCount + 1) * sizeof(uint64_t);
                const uint64_t newVector =
                    state->primitives.allocateGuestMemory(pointerBytes);
                if (newVector == 0) {
                    frame.generalPurpose[0] = kGlobNoSpace;
                    return core::Status::ok();
                }
                std::vector<uint64_t> pointers(offsets + totalCount + 1, 0);
                for (size_t index = 0; index < existingPointers.size(); ++index) {
                    pointers[offsets + index] = existingPointers[index];
                }
                bool allocationFailed = false;
                for (size_t index = 0; index < matches.size(); ++index) {
                    const uint64_t string = state->primitives.allocateGuestMemory(
                        matches[index].size() + 1);
                    if (string == 0) { allocationFailed = true; break; }
                    std::memcpy(reinterpret_cast<void*>(string), matches[index].c_str(),
                                matches[index].size() + 1);
                    pointers[offsets + existingPointers.size() + index] = string;
                }
                if (allocationFailed) {
                    for (size_t index = offsets + existingPointers.size();
                         index < pointers.size(); ++index) {
                        if (pointers[index] != 0)
                            state->primitives.releaseGuestMemory(pointers[index]);
                    }
                    state->primitives.releaseGuestMemory(newVector);
                    frame.generalPurpose[0] = kGlobNoSpace;
                    return core::Status::ok();
                }
                std::memcpy(reinterpret_cast<void*>(newVector), pointers.data(),
                            pointerBytes);
                if (existingVector != 0 && existingVector != newVector) {
                    state->primitives.releaseGuestMemory(existingVector);
                }
                const uint64_t pathCount = totalCount;
                const uint64_t matchCount = matches.size();
                std::memset(globBytes, 0, 88);
                std::memcpy(globBytes + 0, &pathCount, 8);
                std::memcpy(globBytes + 8, &matchCount, 8);
                std::memcpy(globBytes + 16, &offsets, 8);
                const int32_t storedFlags = static_cast<int32_t>(flags);
                std::memcpy(globBytes + 24, &storedFlags, 4);
                std::memcpy(globBytes + 32, &newVector, 8);
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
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
                std::string text = darwinAbsolutePathFromHost(current);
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
                const std::string text =
                    darwinAbsolutePathFromHost(target.string());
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
                    path = darwinAbsolutePathFromHost(path);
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
                std::string mount = darwinAbsolutePathFromHost(path);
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
                const std::string resolved =
                    darwinAbsolutePathFromHost(std::string(fullPath, length));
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
            if (symbol == "strftime" || symbol == "strftime_l") {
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
                int thirdSelector = 0;
                int fourthSelector = 0;
                if (byName) {
                    auto status = readGuestCString(frame, frame.generalPurpose[0], name,
                                                   "sysctlbyname name");
                    if (!status) return status;
                    selector = -1;
                } else {
                    const size_t nameCount =
                        static_cast<size_t>(frame.generalPurpose[1]);
                    if (nameCount == 0 || nameCount > 16) {
                        setDarwinErrno(state, kDarwinEINVAL);
                        frame.generalPurpose[0] = ~uint64_t{0};
                        return core::Status::ok();
                    }
                    const auto* mib = readableGuestBytes(
                        frame, frame.generalPurpose[0],
                        nameCount * sizeof(int32_t));
                    if (mib == nullptr) {
                        setDarwinErrno(state, kDarwinEFAULT);
                        frame.generalPurpose[0] = ~uint64_t{0};
                        return core::Status::ok();
                    }
                    int32_t values[16]{};
                    std::memcpy(values, mib,
                                nameCount * sizeof(int32_t));
                    selector = values[0];
                    subselector = values[1];
                    if (nameCount >= 3) thirdSelector = values[2];
                    if (nameCount >= 4) fourthSelector = values[3];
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
                } else if (selector == 1 && subselector == 14 &&
                           thirdSelector == 1) {  // CTL_KERN, KERN_PROC, KERN_PROC_PID
                    // arm64 sizeof(struct kinfo_proc) is 648 bytes. A
                    // non-traced process clears P_TRACED, which callers such
                    // as DVTFoundation's CurrentProcessIsBeingDebugged probe
                    // read from kp_proc.p_flag. The pid is the fourth MIB
                    // element (fourthSelector).
                    (void)fourthSelector;
                    payload.assign(648, 0);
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
                const char* executable = state->executablePathValue;
                if (executable == nullptr || executable[0] == '\0') {
                    executable = state->programNameValue;
                }
                std::string executablePath =
                    executable != nullptr && executable[0] != '\0'
                        ? darwinAbsolutePathFromHost(executable)
                        : std::string("/Xcode");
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
            if (symbol == "os_system_version_get_current_version") {
                uint32_t major = 26, minor = 0, patch = 0;
                if (const char* configured =
                        std::getenv("MOSAIC_DARWIN_OS_VERSION");
                    configured != nullptr && configured[0] != '\0') {
                    unsigned parsed[3]{};
                    const int matched =
                        std::sscanf(configured, "%u.%u.%u", &parsed[0],
                                    &parsed[1], &parsed[2]);
                    if (matched >= 1) {
                        major = parsed[0];
                        minor = matched >= 2 ? parsed[1] : 0;
                        patch = matched >= 3 ? parsed[2] : 0;
                    }
                }
                const uint32_t version[3]{major, minor, patch};
                auto status = writeGuestValue(
                    frame, frame.generalPurpose[0], version, sizeof(version),
                    "os_system_version_get_current_version output");
                if (!status) return status;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "_availability_version_check") {
                // Availability queries are evaluated against the modern Darwin
                // runtime generation presented by Mosaic.
                frame.generalPurpose[0] = 1;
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
                status = state->returnArena.store(
                    darwinAbsolutePathFromHost(path), address);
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

namespace {
bool applyDarwinModeToPath(const std::string& path, int mode) {
    const DWORD attributes = GetFileAttributesA(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) return false;
    DWORD updated = attributes;
    if ((mode & 0200) == 0) updated |= FILE_ATTRIBUTE_READONLY;
    else updated &= ~FILE_ATTRIBUTE_READONLY;
    return SetFileAttributesA(path.c_str(), updated) != FALSE;
}

constexpr uint32_t kCtypeAlpha = 0x00000100U;
constexpr uint32_t kCtypeCntrl = 0x00000200U;
constexpr uint32_t kCtypeDigit = 0x00000400U;
constexpr uint32_t kCtypeGraph = 0x00000800U;
constexpr uint32_t kCtypeLower = 0x00001000U;
constexpr uint32_t kCtypePunct = 0x00002000U;
constexpr uint32_t kCtypeSpace = 0x00004000U;
constexpr uint32_t kCtypeUpper = 0x00008000U;
constexpr uint32_t kCtypeXDigit = 0x00010000U;
constexpr uint32_t kCtypeBlank = 0x00020000U;
constexpr uint32_t kCtypePrint = 0x00040000U;

uint32_t darwinCTypeBits(uint32_t value) {
    if (value > 0x7FU) return 0;
    const int ch = static_cast<int>(value);
    uint32_t bits = 0;
    if (std::isalpha(ch)) bits |= kCtypeAlpha;
    if (std::iscntrl(ch)) bits |= kCtypeCntrl;
    if (std::isdigit(ch)) bits |= kCtypeDigit;
    if (std::isgraph(ch)) bits |= kCtypeGraph;
    if (std::islower(ch)) bits |= kCtypeLower;
    if (std::ispunct(ch)) bits |= kCtypePunct;
    if (std::isspace(ch)) bits |= kCtypeSpace;
    if (std::isupper(ch)) bits |= kCtypeUpper;
    if (std::isxdigit(ch)) bits |= kCtypeXDigit;
    if (ch == ' ' || ch == '\t') bits |= kCtypeBlank;
    if (std::isprint(ch)) bits |= kCtypePrint;
    return bits;
}

void appendUtf8Codepoint(std::string& out, uint32_t codepoint) {
    if (codepoint < 0x80) {
        out.push_back(static_cast<char>(codepoint));
    } else if (codepoint < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (codepoint >> 6)));
        out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else if (codepoint < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (codepoint >> 12)));
        out.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (codepoint >> 18)));
        out.push_back(static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    }
}

core::Status readGuestWideString(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t address,
    std::string& utf8, std::vector<size_t>* unitOffsets = nullptr) {
    utf8.clear();
    if (unitOffsets != nullptr) unitOffsets->clear();
    if (address == 0) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "wide string is null");
    }
    for (size_t index = 0; index < (1U << 20); ++index) {
        const auto* unit = readableGuestBytes(frame, address + index * 4, 4);
        if (unit == nullptr) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "wide string is outside readable guest memory");
        }
        uint32_t codepoint = 0;
        std::memcpy(&codepoint, unit, 4);
        if (codepoint == 0) {
            if (unitOffsets != nullptr) unitOffsets->push_back(utf8.size());
            break;
        }
        if (unitOffsets != nullptr) unitOffsets->push_back(utf8.size());
        appendUtf8Codepoint(utf8, codepoint);
    }
    return core::Status::ok();
}
}  // namespace

core::Status bindDarwinLibcxxSupport(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(identity));
    return bindWin32ProviderCall("libSystem", identity, bridge,
        [state, symbol](auto& frame) -> core::Status {
            // ---- ctype extensions ----
            if (symbol == "__tolower" || symbol == "__toupper" ||
                symbol == "___tolower_l" || symbol == "___toupper_l") {
                const int ch = static_cast<int>(static_cast<int32_t>(
                    frame.generalPurpose[0]));
                const bool upper = symbol == "__toupper" || symbol == "___toupper_l";
                frame.generalPurpose[0] = static_cast<uint64_t>(
                    static_cast<int64_t>(upper ? std::toupper(ch) : std::tolower(ch)));
                return core::Status::ok();
            }
            if (symbol == "__maskrune" || symbol == "__maskrune_l") {
                const uint32_t value = static_cast<uint32_t>(frame.generalPurpose[0]);
                const uint32_t mask = static_cast<uint32_t>(frame.generalPurpose[1]);
                frame.generalPurpose[0] = darwinCTypeBits(value) & mask;
                return core::Status::ok();
            }
            // ---- Mach ulock / random ----
            if (symbol == "__ulock_wait") {
                const uint64_t address = frame.generalPurpose[1];
                const uint32_t expected = static_cast<uint32_t>(frame.generalPurpose[2]);
                const uint32_t timeoutMicros = static_cast<uint32_t>(frame.generalPurpose[3]);
                if (address == 0) {
                    frame.generalPurpose[0] = kDarwinEINVAL;
                    return core::Status::ok();
                }
                const auto* bytes = readableGuestBytes(frame, address, 4);
                if (bytes == nullptr) {
                    frame.generalPurpose[0] = kDarwinEFAULT;
                    return core::Status::ok();
                }
                uint32_t current = 0;
                std::memcpy(&current, bytes, 4);
                if (current != expected) {
                    frame.generalPurpose[0] = 35;  // EAGAIN
                    return core::Status::ok();
                }
                const DWORD timeoutMs = timeoutMicros == 0 ? INFINITE
                    : (std::max<DWORD>)(1U, timeoutMicros / 1000U);
                const BOOL waited = WaitOnAddress(
                    reinterpret_cast<volatile VOID*>(address), &current, 4, timeoutMs);
                if (waited) {
                    frame.generalPurpose[0] = 0;
                } else {
                    frame.generalPurpose[0] =
                        GetLastError() == ERROR_TIMEOUT ? 60U : 35U;  // ETIMEDOUT/EAGAIN
                }
                return core::Status::ok();
            }
            if (symbol == "__ulock_wake") {
                const uint64_t address = frame.generalPurpose[1];
                if (address != 0) WakeByAddressAll(reinterpret_cast<PVOID>(address));
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "arc4random") {
                static std::random_device device;
                frame.generalPurpose[0] = device();
                return core::Status::ok();
            }
            // ---- message catalogs / asprintf ----
            if (symbol == "vasprintf") {
                const uint64_t outPointer = frame.generalPurpose[0];
                std::string formatted;
                auto formatStatus = formatGuestVarArgs(
                    frame, frame.generalPurpose[1], frame.generalPurpose[2],
                    formatted);
                if (!formatStatus) {
                    setDarwinErrno(state, kDarwinEINVAL);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                if (outPointer == 0) {
                    setDarwinErrno(state, kDarwinEINVAL);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                const uint64_t block = state->primitives.allocateGuestMemory(
                    formatted.size() + 1U);
                if (block == 0) {
                    setDarwinErrno(state, kDarwinENOMEM);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                auto* destination = writableGuestBytes(
                    frame, block, formatted.size() + 1U);
                if (destination == nullptr) {
                    setDarwinErrno(state, kDarwinEINVAL);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                std::memcpy(destination, formatted.data(), formatted.size());
                destination[formatted.size()] = '\0';
                auto writeStatus = writeGuestValue(
                    frame, outPointer, &block, sizeof(block),
                    "vasprintf output");
                if (!writeStatus) return writeStatus;
                frame.generalPurpose[0] = formatted.size();
                return core::Status::ok();
            }
            if (symbol == "asprintf_l" || symbol == "asprintf") {
                const uint64_t outPointer = frame.generalPurpose[0];
                if (outPointer != 0) {
                    uint64_t zero = 0;
                    (void)writeGuestValue(frame, outPointer, &zero, sizeof(zero),
                                          "asprintf output");
                }
                setDarwinErrno(state, kDarwinENOMEM);
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol == "catopen") {
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol == "catgets") {
                frame.generalPurpose[0] = frame.generalPurpose[3];
                return core::Status::ok();
            }
            if (symbol == "catclose") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "copyfile_state_alloc") {
                frame.generalPurpose[0] = state->primitives.allocateGuestMemory(16);
                return core::Status::ok();
            }
            if (symbol == "copyfile_state_free") {
                if (frame.generalPurpose[0] != 0)
                    state->primitives.releaseGuestMemory(frame.generalPurpose[0]);
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            // ---- filesystem extras ----
            if (symbol == "fchmodat") {
                const int dirFd = static_cast<int>(frame.generalPurpose[0]);
                std::string path;
                auto status = readGuestCString(frame, frame.generalPurpose[1], path,
                                               "fchmodat path");
                if (!status) return status;
                bool ok = false;
                path = resolveAtPath(frame, dirFd, path, ok);
                if (!ok) {
                    setDarwinErrno(state, kDarwinEBADF);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                if (applyDarwinModeToPath(path, static_cast<int>(frame.generalPurpose[2]))) {
                    frame.generalPurpose[0] = 0;
                } else {
                    setDarwinErrno(state, darwinErrnoFromWin32Error(GetLastError()));
                    frame.generalPurpose[0] = ~uint64_t{0};
                }
                return core::Status::ok();
            }
            if (symbol == "fdopendir") {
                const int descriptor = static_cast<int>(frame.generalPurpose[0]);
                const intptr_t rawHandle = _get_osfhandle(descriptor);
                if (rawHandle == -1) {
                    setDarwinErrno(state, kDarwinEBADF);
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                char buffer[4096];
                const DWORD length = GetFinalPathNameByHandleA(
                    reinterpret_cast<HANDLE>(rawHandle), buffer, sizeof(buffer),
                    FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
                if (length == 0 || length >= sizeof(buffer)) {
                    setDarwinErrno(state, kDarwinEIO);
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                std::string path(buffer, length);
                if (path.rfind("\\\\?\\", 0) == 0) path.erase(0, 4);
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
            if (symbol == "statvfs") {
                std::string path;
                auto status = readGuestCString(frame, frame.generalPurpose[0], path,
                                               "statvfs path");
                if (!status) return status;
                if (GetFileAttributesA(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
                    setDarwinErrno(state, kDarwinENOENT);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                ULARGE_INTEGER available{}, total{}, freeBytes{};
                if (!GetDiskFreeSpaceExA(path.c_str(), &available, &total, &freeBytes)) {
                    setDarwinErrno(state, darwinErrnoFromWin32Error(GetLastError()));
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                auto* out = writableGuestBytes(frame, frame.generalPurpose[1], 64);
                if (out == nullptr) return invalidGuestMemory("statvfs");
                std::memset(out, 0, 64);
                const uint64_t blockSize = 4096;
                const uint64_t blocks = total.QuadPart / blockSize;
                const uint64_t bfree = freeBytes.QuadPart / blockSize;
                const uint64_t bavail = available.QuadPart / blockSize;
                writeLittle64(out, 0, blockSize);
                writeLittle64(out, 8, blockSize);
                writeLittle32(out, 16, static_cast<uint32_t>(blocks));
                writeLittle32(out, 20, static_cast<uint32_t>(bfree));
                writeLittle32(out, 24, static_cast<uint32_t>(bavail));
                writeLittle64(out, 40, 0);
                writeLittle64(out, 48, 0);
                writeLittle64(out, 56, 255);
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "utimensat") {
                const int dirFd = static_cast<int>(frame.generalPurpose[0]);
                std::string path;
                auto status = readGuestCString(frame, frame.generalPurpose[1], path,
                                               "utimensat path");
                if (!status) return status;
                bool ok = false;
                path = resolveAtPath(frame, dirFd, path, ok);
                if (!ok) {
                    setDarwinErrno(state, kDarwinEBADF);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                std::array<FILETIME, 2> times{};
                const uint64_t timesAddress = frame.generalPurpose[2];
                if (timesAddress == 0) {
                    GetSystemTimeAsFileTime(&times[0]);
                    times[1] = times[0];
                } else {
                    const auto* raw = readableGuestBytes(frame, timesAddress, 32);
                    if (raw == nullptr)
                        return core::Status::error(core::StatusCode::InvalidFormat,
                                                   "utimensat times are unreadable");
                    auto toFileTime = [](const uint8_t* rawTimespec, FILETIME& out) {
                        int64_t sec = 0, nsec = 0;
                        std::memcpy(&sec, rawTimespec, 8);
                        std::memcpy(&nsec, rawTimespec + 8, 8);
                        const uint64_t ticks =
                            static_cast<uint64_t>(sec + 11644473600LL) * 10000000ULL +
                            static_cast<uint64_t>(nsec / 100);
                        out.dwLowDateTime = static_cast<DWORD>(ticks & 0xFFFFFFFFULL);
                        out.dwHighDateTime = static_cast<DWORD>(ticks >> 32);
                    };
                    toFileTime(raw, times[0]);
                    toFileTime(raw + 16, times[1]);
                }
                const HANDLE handle = CreateFileA(
                    path.c_str(), FILE_WRITE_ATTRIBUTES,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                    OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
                if (handle == INVALID_HANDLE_VALUE) {
                    setDarwinErrno(state, darwinErrnoFromWin32Error(GetLastError()));
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                const BOOL changed = SetFileTime(handle, nullptr, &times[0], &times[1]);
                const DWORD error = changed ? 0 : GetLastError();
                CloseHandle(handle);
                if (changed) frame.generalPurpose[0] = 0;
                else {
                    setDarwinErrno(state, darwinErrnoFromWin32Error(error));
                    frame.generalPurpose[0] = ~uint64_t{0};
                }
                return core::Status::ok();
            }
            // ---- stdio additions ----
            if (symbol == "fseeko") {
                FILE* stream = hostStream(frame.generalPurpose[0]);
                frame.generalPurpose[0] = static_cast<uint64_t>(
                    static_cast<int64_t>(_fseeki64(
                        stream, static_cast<__int64>(frame.generalPurpose[1]),
                        static_cast<int>(frame.generalPurpose[2]))));
                return core::Status::ok();
            }
            if (symbol == "ftello") {
                FILE* stream = hostStream(frame.generalPurpose[0]);
                frame.generalPurpose[0] = static_cast<uint64_t>(
                    static_cast<int64_t>(_ftelli64(stream)));
                return core::Status::ok();
            }
            if (symbol == "ftruncate") {
                const int descriptor = static_cast<int>(frame.generalPurpose[0]);
                errno = 0;
                if (_chsize_s(descriptor, static_cast<__int64>(frame.generalPurpose[1])) != 0) {
                    setDarwinErrno(state, darwinErrnoFromHost(errno));
                    frame.generalPurpose[0] = ~uint64_t{0};
                } else {
                    frame.generalPurpose[0] = 0;
                }
                return core::Status::ok();
            }
            if (symbol == "truncate") {
                std::string path;
                auto status = readGuestCString(frame, frame.generalPurpose[0], path,
                                               "truncate path");
                if (!status) return status;
                errno = 0;
                const int descriptor = _open(path.c_str(), _O_RDWR | _O_BINARY);
                if (descriptor < 0) {
                    setDarwinErrno(state, darwinErrnoFromHost(errno));
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                const int result = _chsize_s(descriptor,
                                             static_cast<__int64>(frame.generalPurpose[1]));
                const int hostError = errno;
                _close(descriptor);
                if (result != 0) {
                    setDarwinErrno(state, darwinErrnoFromHost(hostError));
                    frame.generalPurpose[0] = ~uint64_t{0};
                } else {
                    frame.generalPurpose[0] = 0;
                }
                return core::Status::ok();
            }
            if (symbol == "remove") {
                std::string path;
                auto status = readGuestCString(frame, frame.generalPurpose[0], path,
                                               "remove path");
                if (!status) return status;
                errno = 0;
                if (std::remove(path.c_str()) != 0) {
                    setDarwinErrno(state, darwinErrnoFromHost(errno));
                    frame.generalPurpose[0] = ~uint64_t{0};
                } else {
                    frame.generalPurpose[0] = 0;
                }
                return core::Status::ok();
            }
            if (symbol == "setbuf") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "getc") {
                FILE* stream = hostStream(frame.generalPurpose[0]);
                frame.generalPurpose[0] = static_cast<uint64_t>(
                    static_cast<int64_t>(std::fgetc(stream)));
                return core::Status::ok();
            }
            if (symbol == "ungetc") {
                FILE* stream = hostStream(frame.generalPurpose[1]);
                frame.generalPurpose[0] = static_cast<uint64_t>(static_cast<int64_t>(
                    std::ungetc(static_cast<int>(frame.generalPurpose[0]), stream)));
                return core::Status::ok();
            }
            if (symbol == "fputwc") {
                const uint32_t codepoint = static_cast<uint32_t>(frame.generalPurpose[0]);
                FILE* stream = hostStream(frame.generalPurpose[1]);
                if (codepoint == 0xFFFFFFFFU) {
                    frame.generalPurpose[0] = 0xFFFFFFFFU;
                    return core::Status::ok();
                }
                std::string encoded;
                appendUtf8Codepoint(encoded, codepoint);
                const bool written = std::fwrite(encoded.data(), 1, encoded.size(),
                                                 stream) == encoded.size();
                frame.generalPurpose[0] = written ? codepoint : 0xFFFFFFFFU;
                return core::Status::ok();
            }
            if (symbol == "getwc") {
                FILE* stream = hostStream(frame.generalPurpose[0]);
                const int lead = std::fgetc(stream);
                if (lead == EOF) {
                    frame.generalPurpose[0] = 0xFFFFFFFFU;
                    return core::Status::ok();
                }
                uint32_t codepoint = static_cast<uint32_t>(lead);
                if ((lead & 0xE0) == 0xC0) {
                    codepoint = static_cast<uint32_t>(lead & 0x1F);
                    for (int k = 0; k < 1; ++k) {
                        const int next = std::fgetc(stream);
                        if (next == EOF) { frame.generalPurpose[0] = 0xFFFFFFFFU; return core::Status::ok(); }
                        codepoint = (codepoint << 6) | static_cast<uint32_t>(next & 0x3F);
                    }
                } else if ((lead & 0xF0) == 0xE0) {
                    codepoint = static_cast<uint32_t>(lead & 0x0F);
                    for (int k = 0; k < 2; ++k) {
                        const int next = std::fgetc(stream);
                        if (next == EOF) { frame.generalPurpose[0] = 0xFFFFFFFFU; return core::Status::ok(); }
                        codepoint = (codepoint << 6) | static_cast<uint32_t>(next & 0x3F);
                    }
                } else if ((lead & 0xF8) == 0xF0) {
                    codepoint = static_cast<uint32_t>(lead & 0x07);
                    for (int k = 0; k < 3; ++k) {
                        const int next = std::fgetc(stream);
                        if (next == EOF) { frame.generalPurpose[0] = 0xFFFFFFFFU; return core::Status::ok(); }
                        codepoint = (codepoint << 6) | static_cast<uint32_t>(next & 0x3F);
                    }
                }
                frame.generalPurpose[0] = codepoint;
                return core::Status::ok();
            }
            if (symbol == "ungetwc") {
                frame.generalPurpose[0] = 0xFFFFFFFFU;
                return core::Status::ok();
            }
            if (symbol == "swprintf") {
                const uint64_t destination = frame.generalPurpose[0];
                const size_t maxLength = static_cast<size_t>(frame.generalPurpose[1]);
                if (destination != 0 && maxLength > 0) {
                    uint32_t zero = 0;
                    (void)writeGuestValue(frame, destination, &zero, sizeof(zero),
                                          "swprintf destination");
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "snprintf_l") {
                const uint64_t destination = frame.generalPurpose[0];
                const size_t size = static_cast<size_t>(frame.generalPurpose[1]);
                if (destination != 0 && size > 0) {
                    auto* out = writableGuestBytes(frame, destination, 1);
                    if (out != nullptr) out[0] = 0;
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "sscanf_l") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "strerror_r") {
                const int value = static_cast<int>(frame.generalPurpose[0]);
                const uint64_t buffer = frame.generalPurpose[1];
                const size_t capacity = static_cast<size_t>(frame.generalPurpose[2]);
                std::string text;
                if (const char* known = darwinErrorText(value); known != nullptr)
                    text = known;
                else
                    text = "Unknown error: " + std::to_string(value);
                if (capacity == 0) {
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                auto* out = writableGuestBytes(frame, buffer, capacity);
                if (out == nullptr) return invalidGuestMemory("strerror_r");
                if (text.size() + 1 > capacity) {
                    std::memcpy(out, text.data(), capacity - 1);
                    out[capacity - 1] = 0;
                    setDarwinErrno(state, kDarwinERANGE);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                std::memcpy(out, text.c_str(), text.size() + 1);
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            // ---- narrow numeric conversions ----
            if (symbol == "strtof" || symbol == "strtold") {
                std::string text;
                auto status = readGuestCString(frame, frame.generalPurpose[0], text,
                                               "strtof input");
                if (!status) return status;
                errno = 0;
                const char* begin = text.c_str();
                char* end = nullptr;
                const double value = std::strtod(begin, &end);
                if (errno == ERANGE) setDarwinErrno(state, kDarwinERANGE);
                if (frame.generalPurpose[1] != 0) {
                    uint64_t endAddress = frame.generalPurpose[0] +
                        static_cast<uint64_t>(end - begin);
                    auto endStatus = writeGuestValue(frame, frame.generalPurpose[1],
                                                     &endAddress, sizeof(endAddress),
                                                     "strtof endptr");
                    if (!endStatus) return endStatus;
                }
                if (symbol == "strtof") {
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
            if (symbol == "strtoll_l" || symbol == "strtoull" || symbol == "strtoull_l") {
                std::string text;
                auto status = readGuestCString(frame, frame.generalPurpose[0], text,
                                               "strtoll input");
                if (!status) return status;
                errno = 0;
                const int base = static_cast<int>(frame.generalPurpose[2]);
                const char* begin = text.c_str();
                char* end = nullptr;
                const bool isUnsigned = symbol != "strtoll_l";
                const long long signedValue = isUnsigned ? 0
                    : std::strtoll(begin, &end, base);
                const unsigned long long unsignedValue = isUnsigned
                    ? std::strtoull(begin, &end, base) : 0;
                if (errno == ERANGE) setDarwinErrno(state, kDarwinERANGE);
                if (frame.generalPurpose[1] != 0) {
                    uint64_t endAddress = frame.generalPurpose[0] +
                        static_cast<uint64_t>(end - begin);
                    auto endStatus = writeGuestValue(frame, frame.generalPurpose[1],
                                                     &endAddress, sizeof(endAddress),
                                                     "strtoll endptr");
                    if (!endStatus) return endStatus;
                }
                frame.generalPurpose[0] = isUnsigned
                    ? static_cast<uint64_t>(unsignedValue)
                    : static_cast<uint64_t>(static_cast<int64_t>(signedValue));
                return core::Status::ok();
            }
            // ---- wide string helpers ----
            if (symbol == "mbrlen_l") {
                const uint64_t address = frame.generalPurpose[0];
                const size_t available = static_cast<size_t>(frame.generalPurpose[1]);
                if (address == 0 || available == 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const auto* bytes = readableGuestBytes(frame, address, 1);
                if (bytes == nullptr) {
                    setDarwinErrno(state, kDarwinEFAULT);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                const unsigned char lead = bytes[0];
                size_t length = 0;
                if (lead < 0x80) length = 1;
                else if ((lead & 0xE0) == 0xC0) length = 2;
                else if ((lead & 0xF0) == 0xE0) length = 3;
                else if ((lead & 0xF8) == 0xF0) length = 4;
                else {
                    setDarwinErrno(state, kDarwinEILSEQ);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                if (length > available) {
                    frame.generalPurpose[0] = ~uint64_t{1};  // (size_t)-2
                    return core::Status::ok();
                }
                frame.generalPurpose[0] = length;
                return core::Status::ok();
            }
            if (symbol == "wctob_l") {
                const int32_t value = static_cast<int32_t>(frame.generalPurpose[0]);
                frame.generalPurpose[0] = static_cast<uint64_t>(
                    static_cast<int64_t>(value >= 0 && value < 128 ? value : EOF));
                return core::Status::ok();
            }
            if (symbol == "wmemchr") {
                const uint64_t address = frame.generalPurpose[0];
                const uint32_t wanted = static_cast<uint32_t>(frame.generalPurpose[1]);
                const size_t count = static_cast<size_t>(frame.generalPurpose[2]);
                frame.generalPurpose[0] = 0;
                for (size_t index = 0; index < count; ++index) {
                    const auto* unit = readableGuestBytes(frame, address + index * 4, 4);
                    if (unit == nullptr) {
                        return core::Status::error(core::StatusCode::InvalidFormat,
                                                   "wmemchr source is unreadable");
                    }
                    uint32_t value = 0;
                    std::memcpy(&value, unit, 4);
                    if (value == wanted) {
                        frame.generalPurpose[0] = address + index * 4;
                        break;
                    }
                }
                return core::Status::ok();
            }
            if (symbol == "wmemcmp") {
                const uint64_t left = frame.generalPurpose[0];
                const uint64_t right = frame.generalPurpose[1];
                const size_t count = static_cast<size_t>(frame.generalPurpose[2]);
                int result = 0;
                for (size_t index = 0; index < count; ++index) {
                    const auto* a = readableGuestBytes(frame, left + index * 4, 4);
                    const auto* b = readableGuestBytes(frame, right + index * 4, 4);
                    if (a == nullptr || b == nullptr) {
                        return core::Status::error(core::StatusCode::InvalidFormat,
                                                   "wmemcmp input is unreadable");
                    }
                    uint32_t av = 0, bv = 0;
                    std::memcpy(&av, a, 4);
                    std::memcpy(&bv, b, 4);
                    if (av != bv) { result = av < bv ? -1 : 1; break; }
                }
                frame.generalPurpose[0] = static_cast<uint64_t>(
                    static_cast<int64_t>(result));
                return core::Status::ok();
            }
            if (symbol == "wcscoll_l") {
                std::string left;
                std::string right;
                auto status = readGuestWideString(frame, frame.generalPurpose[0], left);
                if (!status) return status;
                status = readGuestWideString(frame, frame.generalPurpose[1], right);
                if (!status) return status;
                const int result = left.compare(right);
                frame.generalPurpose[0] = static_cast<uint64_t>(
                    static_cast<int64_t>(result < 0 ? -1 : result > 0 ? 1 : 0));
                return core::Status::ok();
            }
            if (symbol == "wcsxfrm_l") {
                const uint64_t destination = frame.generalPurpose[0];
                std::string source;
                std::vector<size_t> offsets;
                auto status = readGuestWideString(frame, frame.generalPurpose[1], source,
                                                  &offsets);
                if (!status) return status;
                const size_t limit = static_cast<size_t>(frame.generalPurpose[2]);
                const size_t sourceUnits = offsets.size() > 0 ? offsets.size() - 1 : 0;
                if (destination != 0 && limit > 0) {
                    std::vector<uint32_t> units;
                    for (size_t index = 0; index < sourceUnits; ++index) {
                        uint32_t unit = 0;
                        const auto* bytes = readableGuestBytes(
                            frame, frame.generalPurpose[1] + index * 4, 4);
                        if (bytes == nullptr) return invalidGuestMemory("wcsxfrm_l");
                        std::memcpy(&unit, bytes, 4);
                        units.push_back(unit);
                    }
                    const size_t count = (std::min)(sourceUnits, limit - 1);
                    for (size_t index = 0; index < count; ++index) {
                        auto writeStatus = writeGuestValue(
                            frame, destination + index * 4, &units[index], 4,
                            "wcsxfrm_l destination");
                        if (!writeStatus) return writeStatus;
                    }
                    const uint32_t zero = 0;
                    auto writeStatus = writeGuestValue(
                        frame, destination + count * 4, &zero, 4,
                        "wcsxfrm_l terminator");
                    if (!writeStatus) return writeStatus;
                }
                frame.generalPurpose[0] = sourceUnits;
                return core::Status::ok();
            }
            if (symbol == "wcsnrtombs_l") {
                const uint64_t destination = frame.generalPurpose[0];
                const uint64_t sourceSlot = frame.generalPurpose[1];
                const size_t maxWide = static_cast<size_t>(frame.generalPurpose[2]);
                const size_t maxBytes = static_cast<size_t>(frame.generalPurpose[3]);
                if (sourceSlot == 0)
                    return core::Status::error(core::StatusCode::InvalidArgument,
                                               "wcsnrtombs_l source pointer is null");
                const auto* slot = readableGuestBytes(frame, sourceSlot, 8);
                if (slot == nullptr) return invalidGuestMemory("wcsnrtombs_l source");
                uint64_t sourceAddress = 0;
                std::memcpy(&sourceAddress, slot, 8);
                std::vector<uint32_t> units;
                for (size_t index = 0; index < maxWide; ++index) {
                    const auto* bytes = readableGuestBytes(
                        frame, sourceAddress + index * 4, 4);
                    if (bytes == nullptr)
                        return core::Status::error(core::StatusCode::InvalidFormat,
                                                   "wcsnrtombs_l source is unreadable");
                    uint32_t unit = 0;
                    std::memcpy(&unit, bytes, 4);
                    if (unit == 0) break;
                    units.push_back(unit);
                }
                std::string encoded;
                size_t consumedUnits = units.size();
                bool truncated = false;
                for (size_t index = 0; index < units.size(); ++index) {
                    std::string piece;
                    appendUtf8Codepoint(piece, units[index]);
                    if (destination != 0 && encoded.size() + piece.size() > maxBytes) {
                        consumedUnits = index;
                        truncated = true;
                        break;
                    }
                    encoded += piece;
                }
                if (destination != 0 && !encoded.empty()) {
                    auto status = writeGuestValue(frame, destination, encoded.data(),
                                                  encoded.size(), "wcsnrtombs_l destination");
                    if (!status) return status;
                }
                const uint64_t nextSource = sourceAddress + consumedUnits * 4;
                auto status = writeGuestValue(frame, sourceSlot, &nextSource, 8,
                                              "wcsnrtombs_l source");
                if (!status) return status;
                if (truncated) {
                    frame.generalPurpose[0] = encoded.size();
                } else {
                    frame.generalPurpose[0] = encoded.size();
                }
                return core::Status::ok();
            }
            if (symbol == "wcstod" || symbol == "wcstof" || symbol == "wcstold") {
                std::string text;
                std::vector<size_t> offsets;
                auto status = readGuestWideString(frame, frame.generalPurpose[0], text,
                                                  &offsets);
                if (!status) return status;
                errno = 0;
                const char* begin = text.c_str();
                char* end = nullptr;
                const double value = std::strtod(begin, &end);
                if (errno == ERANGE) setDarwinErrno(state, kDarwinERANGE);
                if (frame.generalPurpose[1] != 0) {
                    const size_t consumedBytes = static_cast<size_t>(end - begin);
                    size_t consumedUnits = offsets.size() > 0 ? offsets.size() - 1 : 0;
                    for (size_t index = 0; index < offsets.size(); ++index) {
                        if (offsets[index] == consumedBytes) { consumedUnits = index; break; }
                    }
                    uint64_t endAddress = frame.generalPurpose[0] + consumedUnits * 4;
                    auto endStatus = writeGuestValue(frame, frame.generalPurpose[1],
                                                     &endAddress, sizeof(endAddress),
                                                     "wcstod endptr");
                    if (!endStatus) return endStatus;
                }
                if (symbol == "wcstof") {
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
            if (symbol == "wcstol" || symbol == "wcstoll" || symbol == "wcstoul" ||
                symbol == "wcstoull") {
                std::string text;
                std::vector<size_t> offsets;
                auto status = readGuestWideString(frame, frame.generalPurpose[0], text,
                                                  &offsets);
                if (!status) return status;
                errno = 0;
                const int base = static_cast<int>(frame.generalPurpose[2]);
                const bool isUnsigned = symbol == "wcstoul" || symbol == "wcstoull";
                const char* begin = text.c_str();
                char* end = nullptr;
                unsigned long long rawUnsigned = 0;
                long long rawSigned = 0;
                if (isUnsigned) rawUnsigned = std::strtoull(begin, &end, base);
                else rawSigned = std::strtoll(begin, &end, base);
                if (errno == ERANGE) setDarwinErrno(state, kDarwinERANGE);
                if (frame.generalPurpose[1] != 0) {
                    const size_t consumedBytes = static_cast<size_t>(end - begin);
                    size_t consumedUnits = offsets.size() > 0 ? offsets.size() - 1 : 0;
                    for (size_t index = 0; index < offsets.size(); ++index) {
                        if (offsets[index] == consumedBytes) { consumedUnits = index; break; }
                    }
                    uint64_t endAddress = frame.generalPurpose[0] + consumedUnits * 4;
                    auto endStatus = writeGuestValue(frame, frame.generalPurpose[1],
                                                     &endAddress, sizeof(endAddress),
                                                     "wcstol endptr");
                    if (!endStatus) return endStatus;
                }
                frame.generalPurpose[0] = isUnsigned
                    ? static_cast<uint64_t>(rawUnsigned)
                    : static_cast<uint64_t>(static_cast<int64_t>(rawSigned));
                return core::Status::ok();
            }
            // ---- unwind stubs (no C++ unwinder on the Windows host yet) ----
            if (symbol == "_Unwind_RaiseException") {
                return core::Status::error(
                    core::StatusCode::Unsupported,
                    "C++ exception unwinding is not available on Win32");
            }
            if (symbol == "_Unwind_DeleteException" ||
                symbol == "_Unwind_SetGR" || symbol == "_Unwind_SetIP") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "_Unwind_GetIP" || symbol == "_Unwind_GetRegionStart" ||
                symbol == "_Unwind_GetLanguageSpecificData") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            // ---- malloc / pthread extensions ----
            if (symbol == "malloc_type_aligned_alloc") {
                const size_t alignment = static_cast<size_t>(frame.generalPurpose[0]);
                const size_t size = static_cast<size_t>(frame.generalPurpose[1]);
                if (alignment == 0 || (alignment & (alignment - 1)) != 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                frame.generalPurpose[0] = state->primitives.allocateGuestMemory(
                    size == 0 ? 1 : size, alignment);
                return core::Status::ok();
            }
            if (symbol == "pthread_mutexattr_init") {
                uint32_t zero = 0;
                auto status = writeGuestValue(frame, frame.generalPurpose[0], &zero,
                                              sizeof(zero), "pthread_mutexattr_init");
                if (!status) return status;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "pthread_mutexattr_destroy") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "pthread_mutexattr_settype") {
                const uint32_t type = static_cast<uint32_t>(frame.generalPurpose[1]);
                auto status = writeGuestValue(frame, frame.generalPurpose[0], &type,
                                              sizeof(type), "pthread_mutexattr_settype");
                if (!status) return status;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "pthread_key_create" || symbol == "pthread_key_init_np") {
                const uint64_t keyPointer = frame.generalPurpose[0];
                uint32_t key = 0;
                {
                    std::lock_guard lock(state->mutex);
                    key = static_cast<uint32_t>(state->nextPThreadKey++);
                }
                auto status = writeGuestValue(frame, keyPointer, &key, sizeof(key),
                                              "pthread_key_create");
                if (!status) return status;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }, guestAddress);
}

core::Status bindDarwinCoreSymbolicationExtras(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(identity));

    // ---- Data globals ------------------------------------------------------
    if (symbol == "NDR_record") {
        guestAddress = providerGuestDataSlot(state, "NDR_record", 64);
        return core::Status::ok();
    }
    if (symbol == "vm_page_mask" || symbol == "vm_kernel_page_size") {
        const uint64_t slot = providerGuestDataSlot(state, symbol, 8);
        if (slot != 0) {
            const uint64_t value = symbol == "vm_page_mask" ? 16383 : 16384;
            std::memcpy(reinterpret_cast<void*>(slot), &value, sizeof(value));
        }
        guestAddress = slot;
        return core::Status::ok();
    }
    if (symbol == "_xpc_type_dictionary" || symbol == "_xpc_type_array" ||
        symbol == "_xpc_type_string" || symbol == "_xpc_type_bool" ||
        symbol == "_xpc_type_int64" || symbol == "_xpc_type_uint64" ||
        symbol == "_xpc_type_double" || symbol == "_xpc_type_uuid" ||
        symbol == "_xpc_error_connection_invalid" ||
        symbol == "_xpc_error_connection_interrupted") {
        size_t index = 0;
        if (symbol == "_xpc_type_dictionary") index = 0;
        else if (symbol == "_xpc_type_array") index = 1;
        else if (symbol == "_xpc_type_string") index = 2;
        else if (symbol == "_xpc_type_bool") index = 3;
        else if (symbol == "_xpc_type_int64") index = 4;
        else if (symbol == "_xpc_type_uint64") index = 5;
        else if (symbol == "_xpc_type_double") index = 6;
        else if (symbol == "_xpc_type_uuid") index = 7;
        else if (symbol == "_xpc_error_connection_invalid") index = 8;
        else index = 9;
        const uint64_t base = providerGuestDataSlot(state, "_xpc_objects", 16 * 8);
        guestAddress = base == 0 ? 0 : base + index * 8;
        return core::Status::ok();
    }

    return bindWin32ProviderCall("libSystem", identity, bridge,
        [state, symbol](auto& frame) -> core::Status {
            // ---- libc additions used by CoreSymbolicationDT -----------------
            if (symbol == "printf") {
                std::string format;
                auto status = readGuestCString(frame, frame.generalPurpose[0],
                                               format, "printf format");
                if (!status) return status;
                const size_t written = std::fwrite(format.data(), 1,
                                                   format.size(), stdout);
                std::fflush(stdout);
                frame.generalPurpose[0] = written;
                return core::Status::ok();
            }
            if (symbol == "puts") {
                std::string text;
                auto status = readGuestCString(frame, frame.generalPurpose[0],
                                               text, "puts text");
                if (!status) return status;
                text.push_back('\n');
                std::fwrite(text.data(), 1, text.size(), stdout);
                std::fflush(stdout);
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "putchar") {
                const int ch = static_cast<int>(frame.generalPurpose[0]);
                std::fputc(ch, stdout);
                std::fflush(stdout);
                frame.generalPurpose[0] = static_cast<uint64_t>(
                    static_cast<int64_t>(ch & 0xFF));
                return core::Status::ok();
            }
            if (symbol == "strcasecmp") {
                std::string left;
                std::string right;
                auto status = readGuestCString(frame, frame.generalPurpose[0],
                                               left, "strcasecmp left");
                if (!status) return status;
                status = readGuestCString(frame, frame.generalPurpose[1],
                                          right, "strcasecmp right");
                if (!status) return status;
                size_t index = 0;
                int result = 0;
                while (index < left.size() || index < right.size()) {
                    const unsigned char a = index < left.size()
                        ? static_cast<unsigned char>(std::tolower(
                              static_cast<unsigned char>(left[index]))) : 0;
                    const unsigned char b = index < right.size()
                        ? static_cast<unsigned char>(std::tolower(
                              static_cast<unsigned char>(right[index]))) : 0;
                    if (a != b) {
                        result = a < b ? -1 : 1;
                        break;
                    }
                    ++index;
                }
                frame.generalPurpose[0] = static_cast<uint64_t>(
                    static_cast<int64_t>(result));
                return core::Status::ok();
            }
            if (symbol == "strpbrk") {
                std::string text;
                std::string accept;
                auto status = readGuestCString(frame, frame.generalPurpose[0],
                                               text, "strpbrk text");
                if (!status) return status;
                status = readGuestCString(frame, frame.generalPurpose[1],
                                          accept, "strpbrk accept");
                if (!status) return status;
                const size_t position = text.find_first_of(accept);
                frame.generalPurpose[0] =
                    position == std::string::npos
                        ? 0 : frame.generalPurpose[0] + position;
                return core::Status::ok();
            }
            if (symbol == "strnstr") {
                std::string needle;
                auto status = readGuestCString(frame, frame.generalPurpose[1],
                                               needle, "strnstr needle");
                if (!status) return status;
                const size_t limit = static_cast<size_t>(frame.generalPurpose[2]);
                const uint8_t* haystack = readableGuestBytes(
                    frame, frame.generalPurpose[0], limit == 0 ? 1 : limit);
                if (haystack == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "strnstr haystack is unreadable");
                }
                if (needle.empty()) {
                    frame.generalPurpose[0] = frame.generalPurpose[0];
                    return core::Status::ok();
                }
                const std::string_view view(
                    reinterpret_cast<const char*>(haystack), limit);
                const size_t found = view.find(needle);
                frame.generalPurpose[0] = found == std::string_view::npos
                    ? 0 : frame.generalPurpose[0] + found;
                return core::Status::ok();
            }
            if (symbol == "strlcat") {
                std::string source;
                auto status = readGuestCString(frame, frame.generalPurpose[1],
                                               source, "strlcat source");
                if (!status) return status;
                const uint64_t destination = frame.generalPurpose[0];
                const size_t capacity = static_cast<size_t>(frame.generalPurpose[2]);
                if (capacity == 0) {
                    frame.generalPurpose[0] = source.size();
                    return core::Status::ok();
                }
                auto* bytes = writableGuestBytes(frame, destination, capacity);
                if (bytes == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "strlcat destination is unreadable");
                }
                const void* nul = std::memchr(bytes, 0, capacity);
                const size_t current = nul == nullptr
                    ? capacity : static_cast<size_t>(
                          static_cast<const uint8_t*>(nul) - bytes);
                if (current == capacity) {
                    frame.generalPurpose[0] = current + source.size();
                    return core::Status::ok();
                }
                const size_t available = capacity - current - 1;
                const size_t copy = (std::min)(available, source.size());
                if (copy != 0) std::memcpy(bytes + current, source.data(), copy);
                bytes[current + copy] = 0;
                frame.generalPurpose[0] = current + source.size();
                return core::Status::ok();
            }
            if (symbol == "unlink") {
                std::string path;
                auto status = readGuestCString(frame, frame.generalPurpose[0],
                                               path, "unlink path");
                if (!status) return status;
                errno = 0;
                if (_unlink(path.c_str()) != 0) {
                    setDarwinErrno(state, darwinErrnoFromHost(errno));
                    frame.generalPurpose[0] = ~uint64_t{0};
                } else {
                    frame.generalPurpose[0] = 0;
                }
                return core::Status::ok();
            }
            if (symbol == "dup") {
                const int result = _dup(static_cast<int>(frame.generalPurpose[0]));
                if (result < 0) {
                    setDarwinErrno(state, darwinErrnoFromHost(errno));
                    frame.generalPurpose[0] = ~uint64_t{0};
                } else {
                    frame.generalPurpose[0] = static_cast<uint64_t>(result);
                }
                return core::Status::ok();
            }
            if (symbol == "pread") {
                const int descriptor = static_cast<int>(frame.generalPurpose[0]);
                const uint64_t buffer = frame.generalPurpose[1];
                const size_t count = static_cast<size_t>(frame.generalPurpose[2]);
                const int64_t offset = static_cast<int64_t>(frame.generalPurpose[3]);
                auto* out = count == 0 ? nullptr
                    : writableGuestBytes(frame, buffer, count);
                if (count != 0 && out == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "pread buffer is unreadable");
                }
                const int64_t saved = _lseeki64(descriptor, 0, SEEK_CUR);
                if (saved >= 0) _lseeki64(descriptor, offset, SEEK_SET);
                const int read = count == 0 ? 0 : _read(
                    descriptor, out,
                    static_cast<unsigned int>(
                        (std::min)(count, static_cast<size_t>(INT_MAX))));
                if (saved >= 0) _lseeki64(descriptor, saved, SEEK_SET);
                if (read < 0) {
                    setDarwinErrno(state, darwinErrnoFromHost(errno));
                    frame.generalPurpose[0] = ~uint64_t{0};
                } else {
                    frame.generalPurpose[0] = static_cast<uint64_t>(read);
                }
                return core::Status::ok();
            }
            if (symbol == "getwd") {
                const uint64_t buffer = frame.generalPurpose[0];
                if (buffer == 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                char cwd[4096] = {};
                if (_getcwd(cwd, sizeof(cwd)) == nullptr) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const std::string guestCwd = darwinAbsolutePathFromHost(cwd);
                auto status = writeGuestValue(frame, buffer, guestCwd.c_str(),
                                              guestCwd.size() + 1,
                                              "getwd buffer");
                if (!status) return status;
                frame.generalPurpose[0] = buffer;
                return core::Status::ok();
            }
            if (symbol == "getprogname") {
                frame.generalPurpose[0] = reinterpret_cast<uint64_t>(
                    state->programNameValue);
                return core::Status::ok();
            }
            if (symbol == "madvise") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "uuid_unparse") {
                const auto* uuidBytes = readableGuestBytes(
                    frame, frame.generalPurpose[0], 16);
                if (uuidBytes == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "uuid_unparse input is unreadable");
                }
                char formatted[37];
                std::snprintf(formatted, sizeof(formatted),
                    "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                    uuidBytes[0], uuidBytes[1], uuidBytes[2], uuidBytes[3],
                    uuidBytes[4], uuidBytes[5], uuidBytes[6], uuidBytes[7],
                    uuidBytes[8], uuidBytes[9], uuidBytes[10], uuidBytes[11],
                    uuidBytes[12], uuidBytes[13], uuidBytes[14], uuidBytes[15]);
                auto status = writeGuestValue(frame, frame.generalPurpose[1],
                                              formatted, sizeof(formatted),
                                              "uuid_unparse output");
                if (!status) return status;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "pthread_cond_init") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "pthread_setname_np") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "pthread_threadid_np") {
                uint64_t token = state->primitives.currentThreadToken();
                if (frame.generalPurpose[1] != 0) {
                    auto status = writeGuestValue(
                        frame, frame.generalPurpose[1], &token, sizeof(token),
                        "pthread_threadid_np out");
                    if (!status) return status;
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }

            // ---- sandbox / crash helpers -----------------------------------
            if (symbol == "sandbox_check") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "_os_crash" || symbol == "_os_assert_log") {
                std::string message;
                (void)readGuestCString(frame, frame.generalPurpose[0], message,
                                       "os crash message");
                return fatalGuest(symbol + ": " + message);
            }
            if (symbol == "mach_error") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "mach_error_string") {
                const std::string text = "Mach error " + std::to_string(
                    static_cast<int32_t>(frame.generalPurpose[0]));
                uint64_t address = 0;
                auto status = state->returnArena.store(text, address);
                if (!status) return status;
                frame.generalPurpose[0] = address;
                return core::Status::ok();
            }
            if (symbol == "mach_host_self") {
                frame.generalPurpose[0] = 1;
                return core::Status::ok();
            }
            if (symbol == "mach_task_is_self") {
                frame.generalPurpose[0] =
                    frame.generalPurpose[0] ==
                            reinterpret_cast<uint64_t>(&state->machTaskSelf) ||
                        frame.generalPurpose[0] == state->machTaskSelf
                    ? 1U : 0U;
                return core::Status::ok();
            }

            // ---- dyld shared cache / process info --------------------------
            if (symbol == "_dyld_get_shared_cache_range") {
                if (frame.generalPurpose[0] != 0) {
                    uint64_t zero = 0;
                    (void)writeGuestValue(frame, frame.generalPurpose[0], &zero,
                                          sizeof(zero),
                                          "_dyld_get_shared_cache_range");
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "_dyld_get_shared_cache_uuid" ||
                symbol == "dyld_shared_cache_copy_uuid") {
                if (frame.generalPurpose[0] != 0) {
                    const uint8_t zeros[16] = {};
                    (void)writeGuestValue(frame, frame.generalPurpose[0], zeros,
                                          sizeof(zeros), symbol);
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "_dyld_shared_cache_real_path" ||
                symbol == "dyld_shared_cache_file_path" ||
                symbol == "dyld_image_get_file_path" ||
                symbol == "dyld_image_get_installname" ||
                symbol == "_dyld_process_info_create" ||
                symbol == "_dyld_process_info_notify" ||
                symbol == "_dyld_process_info_notify_main" ||
                symbol == "_dyld_process_info_notify_release" ||
                symbol == "_dyld_process_info_release" ||
                symbol == "_dyld_process_info_for_each_image" ||
                symbol == "_dyld_process_info_get_cache" ||
                symbol == "_dyld_process_info_get_platform" ||
                symbol == "_dyld_process_info_get_state" ||
                symbol == "dyld_process_create_for_task" ||
                symbol == "dyld_process_dispose" ||
                symbol == "dyld_process_snapshot_create_for_process" ||
                symbol == "dyld_process_snapshot_dispose" ||
                symbol == "dyld_process_snapshot_for_each_image" ||
                symbol == "dyld_process_snapshot_get_shared_cache" ||
                symbol == "dyld_shared_cache_for_each_file" ||
                symbol == "dyld_shared_cache_for_each_image" ||
                symbol == "dyld_shared_cache_find_iterate_text" ||
                symbol == "dyld_shared_cache_get_base_address" ||
                symbol == "dyld_shared_cache_get_mapped_size" ||
                symbol == "dyld_shared_cache_is_mapped_private" ||
                symbol == "dyld_for_each_installed_shared_cache" ||
                symbol == "dyld_image_content_for_segment" ||
                symbol == "dyld_image_copy_uuid" ||
                symbol == "dyld_image_for_each_segment_info" ||
                symbol == "dyld_is_simulator_platform") {
                if (symbol == "dyld_is_simulator_platform") {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                if (symbol == "dyld_image_copy_uuid" &&
                    frame.generalPurpose[1] != 0) {
                    const uint8_t zeros[16] = {};
                    (void)writeGuestValue(frame, frame.generalPurpose[1], zeros,
                                          sizeof(zeros), symbol);
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }

            // ---- Mach / task / thread / process introspection --------------
            if (symbol == "mach_msg_send" || symbol == "mach_msg_server_once" ||
                symbol == "mach_port_allocate" ||
                symbol == "mach_port_get_context" ||
                symbol == "mach_port_insert_right" ||
                symbol == "mach_port_mod_refs" ||
                symbol == "mach_port_set_context" ||
                symbol == "mach_vm_allocate" || symbol == "mach_vm_deallocate" ||
                symbol == "mach_vm_protect" || symbol == "mach_vm_read_overwrite" ||
                symbol == "mach_vm_region_recurse" || symbol == "mach_vm_remap_new" ||
                symbol == "task_info" || symbol == "task_map_corpse_info_64" ||
                symbol == "task_read_for_pid" || symbol == "task_resume" ||
                symbol == "task_resume2" || symbol == "task_suspend2" ||
                symbol == "thread_get_state" || symbol == "thread_set_exception_ports" ||
                symbol == "task_set_exception_ports" || symbol == "host_info" ||
                symbol == "kas_info" || symbol == "pid_for_task" ||
                symbol == "vm_map_page_query") {
                frame.generalPurpose[0] = 5;  // KERN_FAILURE
                return core::Status::ok();
            }
            if (symbol == "proc_name" || symbol == "proc_pidinfo" ||
                symbol == "proc_pidpath") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }, guestAddress);
}

// ---- Shared helpers for the dynamic-closure libSystem batch ----------------

struct ProviderCryptoState {
    std::mutex mutex;
    std::unordered_map<uint64_t, std::vector<uint8_t>> pending;
};

ProviderCryptoState& providerCryptoState() {
    static ProviderCryptoState value;
    return value;
}

bool bcryptHash(const wchar_t* algorithm, const uint8_t* data, size_t size,
                uint8_t* digest, ULONG digestLength) {
    BCRYPT_ALG_HANDLE algorithmHandle = nullptr;
    BCRYPT_HASH_HANDLE hashHandle = nullptr;
    bool ok = false;
    if (BCryptOpenAlgorithmProvider(&algorithmHandle, algorithm, nullptr, 0) == 0) {
        ok = BCryptCreateHash(algorithmHandle, &hashHandle, nullptr, 0,
                              nullptr, 0, 0) == 0;
        if (ok) {
            const uint8_t empty = 0;
            const uint8_t* input = data == nullptr || size == 0 ? &empty : data;
            size_t remaining = size;
            size_t offset = 0;
            while (ok && remaining > 0) {
                const ULONG chunk = static_cast<ULONG>(
                    (std::min)(remaining, static_cast<size_t>(0x40000000U)));
                ok = BCryptHashData(hashHandle,
                                    const_cast<PUCHAR>(input + offset),
                                    chunk, 0) == 0;
                offset += chunk;
                remaining -= chunk;
            }
            if (ok) {
                ok = BCryptFinishHash(hashHandle, digest, digestLength, 0) == 0;
            }
        }
        if (hashHandle != nullptr) BCryptDestroyHash(hashHandle);
        BCryptCloseAlgorithmProvider(algorithmHandle, 0);
    }
    return ok;
}

uint64_t providerGuestString(
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    std::string_view key, std::string_view text) {
    const uint64_t slot = providerGuestDataSlot(state, key, text.size() + 1);
    if (slot != 0) {
        std::memcpy(reinterpret_cast<void*>(slot), text.data(), text.size());
        reinterpret_cast<char*>(slot)[text.size()] = '\0';
    }
    return slot;
}

const char* darwinSignalName(int index) {
    static const char* const names[32] = {
        "NO SIGNAL", "HUP", "INT", "QUIT", "ILL", "TRAP", "ABRT", "EMT",
        "FPE", "KILL", "BUS", "SEGV", "SYS", "PIPE", "ALRM", "TERM",
        "URG", "STOP", "TSTP", "CONT", "CHLD", "TTIN", "TTOU", "IO",
        "XCPU", "XFSZ", "VTALRM", "PROF", "WINCH", "INFO", "USR1", "USR2",
    };
    return index >= 0 && index < 32 ? names[index] : "UNKNOWN";
}

uint64_t ensureSignalTable(
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    std::string_view key) {
    static std::mutex tableMutex;
    std::lock_guard lock(tableMutex);
    const uint64_t array = providerGuestDataSlot(state, key, 64 * sizeof(uint64_t));
    if (array == 0) return 0;
    auto* entries = reinterpret_cast<uint64_t*>(array);
    for (int index = 0; index < 32; ++index) {
        if (entries[index] == 0) {
            const std::string stringKey = std::string(key) + "_" +
                                          std::to_string(index);
            entries[index] = providerGuestString(
                state, stringKey, darwinSignalName(index));
        }
    }
    for (int index = 32; index < 64; ++index) {
        if (entries[index] == 0) {
            const std::string stringKey = std::string(key) + "_" +
                                          std::to_string(index);
            entries[index] = providerGuestString(state, stringKey, "UNKNOWN");
        }
    }
    return array;
}

core::Status readGuestCStringForState(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t address,
    std::string& out, std::string_view label) {
    return readGuestCString(frame, address, out, label);
}

core::Status guestMakeTempEntry(
    const exec::AArch64GuestServiceCallFrame& frame,
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t templateAddress, size_t suffixLength, bool directory,
    int extraFlags, uint64_t& result, const char* symbolName) {
    result = directory ? 0 : ~uint64_t{0};
    std::string pattern;
    auto status = readGuestCStringForState(frame, templateAddress, pattern,
                                           symbolName);
    if (!status) return status;
    if (pattern.size() < 6 + suffixLength) {
        setDarwinErrno(state, kDarwinEINVAL);
        return core::Status::ok();
    }
    const size_t prefixLength = pattern.size() - suffixLength - 6;
    const std::string_view letters = pattern.substr(prefixLength, 6);
    if (letters != "XXXXXX") {
        setDarwinErrno(state, kDarwinEINVAL);
        return core::Status::ok();
    }
    static std::mutex randomMutex;
    static std::mt19937_64 generator{std::random_device{}()};
    static constexpr char kAlphabet[] =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    for (int attempt = 0; attempt < 256; ++attempt) {
        std::string candidate = pattern;
        {
            std::lock_guard lock(randomMutex);
            for (size_t index = 0; index < 6; ++index) {
                candidate[prefixLength + index] =
                    kAlphabet[generator() % (sizeof(kAlphabet) - 1)];
            }
        }
        if (directory) {
            if (_mkdir(candidate.c_str()) == 0) {
                auto writeStatus = writeGuestValue(
                    frame, templateAddress, candidate.c_str(),
                    candidate.size() + 1, symbolName);
                if (!writeStatus) return writeStatus;
                result = templateAddress;
                return core::Status::ok();
            }
        } else {
            int flags = _O_CREAT | _O_EXCL | _O_RDWR | _O_BINARY;
            if ((extraFlags & kDarwinOCloExec) != 0) {
                // Windows CRT has no O_CLOEXEC equivalent here.
            }
            errno = 0;
            const int descriptor = _open(candidate.c_str(), flags,
                                         _S_IREAD | _S_IWRITE);
            if (descriptor >= 0) {
                auto writeStatus = writeGuestValue(
                    frame, templateAddress, candidate.c_str(),
                    candidate.size() + 1, symbolName);
                if (!writeStatus) {
                    _close(descriptor);
                    return writeStatus;
                }
                result = static_cast<uint64_t>(static_cast<int64_t>(descriptor));
                return core::Status::ok();
            }
            if (errno == EEXIST) continue;
            setDarwinErrno(state, darwinErrnoFromHost(errno));
            return core::Status::ok();
        }
    }
    setDarwinErrno(state, kDarwinEEXIST);
    return core::Status::ok();
}

enum class GuestSortMode { Plain, WithContext, Block };
core::Status guestSortArray(
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    exec::AArch64GuestServiceCallFrame& frame, uint64_t base, size_t count,
    size_t elementSize, uint64_t callback, uint64_t context,
    GuestSortMode mode) {
    if (base == 0 || count < 2 || elementSize == 0 || callback == 0)
        return core::Status::ok();
    if (count > std::numeric_limits<size_t>::max() / elementSize) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "sort element count overflows");
    }
    const size_t total = count * elementSize;
    auto* data = writableGuestBytes(frame, base, total);
    if (data == nullptr) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "sort array is not writable guest memory");
    }
    std::vector<uint8_t> scratch(elementSize);
    auto compare = [&](size_t left, size_t right, int& order) -> core::Status {
        std::array<uint64_t, 8> arguments{};
        uint64_t target = callback;
        size_t argumentCount = 2;
        arguments[0] = base + static_cast<uint64_t>(left * elementSize);
        arguments[1] = base + static_cast<uint64_t>(right * elementSize);
        if (mode == GuestSortMode::WithContext) {
            arguments[2] = context;
            argumentCount = 3;
        } else if (mode == GuestSortMode::Block) {
            const auto* block = readableGuestBytes(frame, callback + 16, 8);
            if (block == nullptr) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "sort comparator block is unreadable");
            }
            std::memcpy(&target, block, sizeof(target));
            arguments[0] = callback;
            argumentCount = 3;
        }
        uint64_t raw = 0;
        auto status = invokeWin32GuestFunctionArgs(state, target, arguments,
                                                   argumentCount, raw);
        if (!status) return status;
        order = static_cast<int32_t>(raw);
        return core::Status::ok();
    };
    auto swapElements = [&](size_t left, size_t right) {
        if (left == right) return;
        std::memcpy(scratch.data(), data + left * elementSize, elementSize);
        std::memcpy(data + left * elementSize, data + right * elementSize,
                    elementSize);
        std::memcpy(data + right * elementSize, scratch.data(), elementSize);
    };
    auto siftDown = [&](size_t root, size_t end) -> core::Status {
        while (true) {
            size_t child = root * 2 + 1;
            if (child >= end) break;
            if (child + 1 < end) {
                int order = 0;
                auto status = compare(child, child + 1, order);
                if (!status) return status;
                if (order < 0) ++child;
            }
            int order = 0;
            auto status = compare(root, child, order);
            if (!status) return status;
            if (order >= 0) break;
            swapElements(root, child);
            root = child;
        }
        return core::Status::ok();
    };
    for (size_t start = count / 2; start > 0; --start) {
        auto status = siftDown(start - 1, count);
        if (!status) return status;
    }
    for (size_t end = count; end > 1; --end) {
        swapElements(0, end - 1);
        auto status = siftDown(0, end - 1);
        if (!status) return status;
    }
    return core::Status::ok();
}

struct DyldAddImageRegistry {
    std::mutex mutex;
    std::vector<uint64_t> callbacks;
};

DyldAddImageRegistry& dyldAddImageRegistry() {
    static DyldAddImageRegistry registry;
    return registry;
}

core::Status notifyWin32LibSystemImageAdded(
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t header, uint64_t slide) {
    if (!state) return core::Status::ok();
    std::vector<uint64_t> callbacks;
    {
        std::lock_guard lock(dyldAddImageRegistry().mutex);
        callbacks = dyldAddImageRegistry().callbacks;
    }
    for (const uint64_t callback : callbacks) {
        std::array<uint64_t, 8> arguments{};
        arguments[0] = header;
        arguments[1] = slide;
        uint64_t result = 0;
        auto status = invokeWin32GuestFunctionArgs(
            state, callback, arguments, 2, result);
        if (!status) return status;
    }
    for (const uint64_t callback : objc::windowsLoadImageFunctions()) {
        std::array<uint64_t, 8> arguments{};
        arguments[0] = header;
        uint64_t result = 0;
        auto status = invokeWin32GuestFunctionArgs(
            state, callback, arguments, 1, result);
        if (!status) return status;
    }
    return core::Status::ok();
}

core::Status notifyWin32LibSystemExistingImages(
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t loadImageCallback) {
    if (!state || loadImageCallback == 0) return core::Status::ok();
    Win32GuestDynamicLoader loader;
    auto status = state->dynamicLinker.snapshot(loader);
    if (!status) return status;
    if (!loader.imageCount || !loader.imageHeader) return core::Status::ok();
    const size_t count = loader.imageCount();
    if (std::getenv("MOSAIC_TRACE_LOADIMAGE")) {
        std::fprintf(stderr,
            "[MosaicLoadImage] existing callback=%llx images=%zu\n",
            static_cast<unsigned long long>(loadImageCallback), count);
    }
    for (size_t index = 0; index < count; ++index) {
        std::array<uint64_t, 8> arguments{};
        arguments[0] = loader.imageHeader(index);
        uint64_t result = 0;
        status = invokeWin32GuestFunctionArgs(
            state, loadImageCallback, arguments, 1, result);
        if (!status) {
            if (std::getenv("MOSAIC_TRACE_LOADIMAGE")) {
                std::fprintf(stderr,
                    "[MosaicLoadImage] existing callback failed image=%zu: %s\n",
                    index, status.message.c_str());
            }
            return status;
        }
    }
    return core::Status::ok();
}

core::Status bindDarwinClosureExtras(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(identity));
    if (symbol == "CCCrypt") {
        return bindWin32ProviderCall("libSystem", identity, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = static_cast<uint64_t>(
                    static_cast<int64_t>(-1));  // kCCUnimplemented
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "__mac_syscall") {
        return bindWin32ProviderCall("libSystem", identity, bridge,
            [state](auto& frame) {
                setDarwinErrno(state, kDarwinENOSYS);
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }, guestAddress);
    }

    // ---- Data globals ------------------------------------------------------
    if (symbol == "vm_page_shift" || symbol == "vm_kernel_page_shift") {
        const uint64_t slot = providerGuestDataSlot(state, symbol, 8);
        if (slot != 0) {
            const uint64_t value = 14;
            std::memcpy(reinterpret_cast<void*>(slot), &value, sizeof(value));
        }
        guestAddress = slot;
        return core::Status::ok();
    }
    if (symbol == "vm_kernel_page_mask") {
        const uint64_t slot = providerGuestDataSlot(state, symbol, 8);
        if (slot != 0) {
            const uint64_t value = 16383;
            std::memcpy(reinterpret_cast<void*>(slot), &value, sizeof(value));
        }
        guestAddress = slot;
        return core::Status::ok();
    }
    if (symbol == "sys_signame") {
        guestAddress = ensureSignalTable(state, "sys_signame");
        return core::Status::ok();
    }
    if (symbol == "sys_siglist") {
        guestAddress = ensureSignalTable(state, "sys_siglist");
        return core::Status::ok();
    }
    if (symbol == "optarg") {
        guestAddress = providerGuestDataSlot(state, "optarg", 8);
        return core::Status::ok();
    }
    if (symbol == "optind") {
        const uint64_t slot = providerGuestDataSlot(state, "optind", 8);
        if (slot != 0) {
            const int32_t value = 1;
            std::memcpy(reinterpret_cast<void*>(slot), &value, sizeof(value));
        }
        guestAddress = slot;
        return core::Status::ok();
    }
    if (symbol == "opterr" || symbol == "optopt" || symbol == "malloc_logger") {
        const uint64_t slot = providerGuestDataSlot(state, symbol, 8);
        if (slot != 0 && symbol == "opterr") {
            const int32_t value = 1;
            std::memcpy(reinterpret_cast<void*>(slot), &value, sizeof(value));
        }
        guestAddress = slot;
        return core::Status::ok();
    }
    if (symbol == "in6addr_any" || symbol == "in6addr_loopback") {
        const uint64_t slot = providerGuestDataSlot(state, symbol, 16);
        if (slot != 0 && symbol == "in6addr_loopback") {
            reinterpret_cast<uint8_t*>(slot)[15] = 1;
        }
        guestAddress = slot;
        return core::Status::ok();
    }
    if (symbol == "APP_SANDBOX_READ" || symbol == "APP_SANDBOX_READ_WRITE" ||
        symbol == "APP_SANDBOX_MACH" || symbol == "APP_SANDBOX_IOKIT_CLIENT" ||
        symbol == "IOS_SANDBOX_APPLICATION_GROUP" ||
        symbol == "IOS_SANDBOX_CONTAINER") {
        struct SandboxStringConstant {
            std::string_view symbol;
            std::string_view value;
        };
        static constexpr SandboxStringConstant kSandboxStringConstants[] = {
            {"APP_SANDBOX_READ", "com.apple.app-sandbox.read"},
            {"APP_SANDBOX_READ_WRITE", "com.apple.app-sandbox.read-write"},
            {"APP_SANDBOX_MACH", "com.apple.app-sandbox.mach"},
            {"APP_SANDBOX_IOKIT_CLIENT", "com.apple.app-sandbox.iokit-client"},
            {"IOS_SANDBOX_APPLICATION_GROUP",
             "com.apple.sandbox.application-group"},
            {"IOS_SANDBOX_CONTAINER", "com.apple.sandbox.container"},
        };
        for (const auto& constant : kSandboxStringConstants) {
            if (symbol != constant.symbol) continue;
            uint64_t slot = 0;
            {
                const std::string key(constant.symbol);
                const std::string textKey = key + "_text";
                slot = providerGuestDataSlot(state, key, 8);
                if (slot != 0) {
                    const uint64_t text = providerGuestString(
                        state, textKey, constant.value);
                    std::memcpy(reinterpret_cast<void*>(slot), &text, sizeof(text));
                }
            }
            guestAddress = slot;
            return core::Status::ok();
        }
    }
    if (symbol == "SANDBOX_EXTENSION_DEFAULT" ||
        symbol == "SANDBOX_CHECK_NO_REPORT" ||
        symbol == "CONTAINER_PERSONA_PRIMARY") {
        const uint64_t slot = providerGuestDataSlot(state, symbol, 8);
        guestAddress = slot;
        return core::Status::ok();
    }
    if (symbol == "_xpc_type_data" || symbol == "_xpc_type_connection" ||
        symbol == "_xpc_type_date" || symbol == "_xpc_type_null" ||
        symbol == "_xpc_error_termination_imminent") {
        static constexpr std::string_view names[] = {
            "_xpc_type_data", "_xpc_type_connection", "_xpc_type_date",
            "_xpc_type_null", "_xpc_error_termination_imminent"};
        size_t index = 0;
        for (size_t i = 0; i < std::size(names); ++i) {
            if (symbol == names[i]) { index = i; break; }
        }
        const uint64_t base = providerGuestDataSlot(
            state, "_xpc_objects2", 8 * 8);
        guestAddress = base == 0 ? 0 : base + index * 8;
        return core::Status::ok();
    }
    if (symbol == "_xpc_event_key_name") {
        const uint64_t slot = providerGuestDataSlot(
            state, "_xpc_event_key_name", 8);
        if (slot != 0) {
            const uint64_t text = providerGuestString(
                state, "_xpc_event_key_name_text", "XPC_EVENT_KEY_NAME");
            std::memcpy(reinterpret_cast<void*>(slot), &text, sizeof(text));
        }
        guestAddress = slot;
        return core::Status::ok();
    }
    if (symbol == "malloc_num_zones") {
        guestAddress = providerGuestDataSlot(state, "malloc_num_zones", 8);
        return core::Status::ok();
    }
    if (symbol == "malloc_zones") {
        const uint64_t slot = providerGuestDataSlot(state, "malloc_zones", 8);
        if (slot != 0) {
            const uint64_t array = providerGuestDataSlot(
                state, "malloc_zones_array", 8);
            std::memcpy(reinterpret_cast<void*>(slot), &array, sizeof(array));
        }
        guestAddress = slot;
        return core::Status::ok();
    }

    return bindWin32ProviderCall("libSystem", identity, bridge,
        [state, symbol](auto& frame) -> core::Status {
            // ---- libc string / stdio ---------------------------------------
            if (symbol == "ferror") {
                frame.generalPurpose[0] = static_cast<uint64_t>(
                    static_cast<int64_t>(std::ferror(hostStream(frame.generalPurpose[0]))));
                return core::Status::ok();
            }
            if (symbol == "clearerr") {
                std::clearerr(hostStream(frame.generalPurpose[0]));
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "fgetc" || symbol == "__srget") {
                frame.generalPurpose[0] = static_cast<uint64_t>(
                    static_cast<int64_t>(std::fgetc(hostStream(frame.generalPurpose[0]))));
                return core::Status::ok();
            }
            if (symbol == "__swbuf") {
                FILE* stream = hostStream(frame.generalPurpose[1]);
                const int result = std::fputc(
                    static_cast<int>(frame.generalPurpose[0]), stream);
                frame.generalPurpose[0] = static_cast<uint64_t>(
                    static_cast<int64_t>(result));
                return core::Status::ok();
            }
            if (symbol == "setvbuf") {
                FILE* stream = hostStream(frame.generalPurpose[0]);
                const int mode = static_cast<int>(frame.generalPurpose[2]);
                const size_t size = static_cast<size_t>(frame.generalPurpose[3]);
                frame.generalPurpose[0] = static_cast<uint64_t>(
                    static_cast<int64_t>(std::setvbuf(stream, nullptr, mode, size)));
                return core::Status::ok();
            }
            if (symbol == "setlinebuf") {
                std::setvbuf(hostStream(frame.generalPurpose[0]), nullptr, _IOLBF, 0);
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "fdopen") {
                std::string mode;
                auto status = readGuestCString(frame, frame.generalPurpose[1],
                                               mode, "fdopen mode");
                if (!status) return status;
                errno = 0;
                FILE* stream = _fdopen(static_cast<int>(frame.generalPurpose[0]),
                                       mode.c_str());
                if (stream == nullptr) {
                    setDarwinErrno(state, darwinErrnoFromHost(errno));
                    frame.generalPurpose[0] = 0;
                } else {
                    frame.generalPurpose[0] = reinterpret_cast<uint64_t>(stream);
                }
                return core::Status::ok();
            }
            if (symbol == "funopen") {
                frame.generalPurpose[0] = 0;
                setDarwinErrno(state, kDarwinENOSYS);
                return core::Status::ok();
            }
            if (symbol == "flsll" || symbol == "flsl") {
                uint64_t value = frame.generalPurpose[0];
                if (symbol == "flsl") value &= 0xFFFFFFFFULL;
                uint64_t index = 0;
                if (value != 0) {
                    unsigned long bit = 0;
                    if (symbol == "flsl") {
                        _BitScanReverse(&bit, static_cast<unsigned long>(value));
                    } else {
                        _BitScanReverse64(&bit, value);
                    }
                    index = static_cast<uint64_t>(bit) + 1;
                }
                frame.generalPurpose[0] = index;
                return core::Status::ok();
            }
            if (symbol == "memmem") {
                const uint64_t haystack = frame.generalPurpose[0];
                const size_t haystackLength = static_cast<size_t>(frame.generalPurpose[1]);
                const uint64_t needle = frame.generalPurpose[2];
                const size_t needleLength = static_cast<size_t>(frame.generalPurpose[3]);
                const auto* haystackBytes = haystackLength == 0 ? nullptr
                    : readableGuestBytes(frame, haystack, haystackLength);
                const auto* needleBytes = needleLength == 0 ? nullptr
                    : readableGuestBytes(frame, needle, needleLength);
                if (haystackLength != 0 && haystackBytes == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "memmem haystack is unreadable");
                }
                if (needleLength != 0 && needleBytes == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "memmem needle is unreadable");
                }
                frame.generalPurpose[0] = 0;
                if (needleLength == 0) {
                    frame.generalPurpose[0] = haystack;
                    return core::Status::ok();
                }
                if (needleLength > haystackLength) return core::Status::ok();
                const std::string_view haystackView(
                    reinterpret_cast<const char*>(haystackBytes), haystackLength);
                const std::string_view needleView(
                    reinterpret_cast<const char*>(needleBytes), needleLength);
                const size_t found = haystackView.find(needleView);
                if (found != std::string_view::npos) {
                    frame.generalPurpose[0] = haystack + found;
                }
                return core::Status::ok();
            }
            if (symbol == "strcspn") {
                std::string text, reject;
                auto status = readGuestCString(frame, frame.generalPurpose[0],
                                               text, "strcspn");
                if (!status) return status;
                status = readGuestCString(frame, frame.generalPurpose[1], reject,
                                          "strcspn reject");
                if (!status) return status;
                frame.generalPurpose[0] = text.find_first_of(reject) == std::string::npos
                    ? text.size() : text.find_first_of(reject);
                return core::Status::ok();
            }
            if (symbol == "strncasecmp") {
                std::string left, right;
                auto status = readGuestCString(frame, frame.generalPurpose[0],
                                               left, "strncasecmp");
                if (!status) return status;
                status = readGuestCString(frame, frame.generalPurpose[1], right,
                                          "strncasecmp");
                if (!status) return status;
                const size_t limit = static_cast<size_t>(frame.generalPurpose[2]);
                const size_t count = (std::min)(limit, (std::min)(left.size(), right.size()));
                int result = 0;
                for (size_t index = 0; index < count; ++index) {
                    const int a = std::tolower(static_cast<unsigned char>(left[index]));
                    const int b = std::tolower(static_cast<unsigned char>(right[index]));
                    if (a != b) { result = a < b ? -1 : 1; break; }
                }
                if (result == 0 && left.size() != right.size() && count < limit) {
                    const int a = count < left.size()
                        ? std::tolower(static_cast<unsigned char>(left[count])) : 0;
                    const int b = count < right.size()
                        ? std::tolower(static_cast<unsigned char>(right[count])) : 0;
                    if (a != b) result = a < b ? -1 : 1;
                    else {
                        const size_t aLen = (std::min)(left.size(), limit);
                        const size_t bLen = (std::min)(right.size(), limit);
                        if (aLen != bLen) result = aLen < bLen ? -1 : 1;
                    }
                }
                frame.generalPurpose[0] = static_cast<uint64_t>(static_cast<int64_t>(result));
                return core::Status::ok();
            }
            if (symbol == "strsignal") {
                const int32_t number = static_cast<int32_t>(frame.generalPurpose[0]);
                std::string text = darwinSignalName(number);
                uint64_t address = 0;
                auto status = state->returnArena.store(text, address);
                if (!status) return status;
                frame.generalPurpose[0] = address;
                return core::Status::ok();
            }
            if (symbol == "basename_r") {
                std::string path;
                auto status = readGuestCString(frame, frame.generalPurpose[0],
                                               path, "basename_r path");
                if (!status) return status;
                while (path.size() > 1 && path.back() == '/') path.pop_back();
                const size_t slash = path.find_last_of('/');
                const std::string base = slash == std::string::npos
                    ? path : path.substr(slash + 1);
                auto writeStatus = writeGuestValue(frame, frame.generalPurpose[1],
                                                   base.c_str(), base.size() + 1,
                                                   "basename_r output");
                if (!writeStatus) return writeStatus;
                frame.generalPurpose[0] = frame.generalPurpose[1];
                return core::Status::ok();
            }
            if (symbol == "memset_pattern4") {
                const uint64_t destination = frame.generalPurpose[0];
                const uint64_t pattern = frame.generalPurpose[1];
                const size_t count = static_cast<size_t>(frame.generalPurpose[2]);
                if (count == 0) { frame.generalPurpose[0] = 0; return core::Status::ok(); }
                const auto* patternBytes = readableGuestBytes(frame, pattern, 4);
                if (patternBytes == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "memset_pattern4 pattern is unreadable");
                }
                uint8_t copy[4];
                std::memcpy(copy, patternBytes, sizeof(copy));
                auto* out = writableGuestBytes(frame, destination, count);
                if (out == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "memset_pattern4 destination is unwritable");
                }
                for (size_t offset = 0; offset < count; offset += 4) {
                    std::memcpy(out + offset, copy,
                                (std::min)(size_t{4}, count - offset));
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "__memset_chk" || symbol == "__memmove_chk" ||
                symbol == "__memcpy_chk") {
                const uint64_t destination = frame.generalPurpose[0];
                const size_t length = static_cast<size_t>(frame.generalPurpose[2]);
                if (length == 0) { frame.generalPurpose[0] = destination; return core::Status::ok(); }
                auto* out = writableGuestBytes(frame, destination, length);
                if (out == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               symbol + " destination is unwritable");
                }
                if (symbol == "__memset_chk") {
                    std::memset(out, static_cast<int>(frame.generalPurpose[1]), length);
                } else {
                    const auto* source = readableGuestBytes(
                        frame, frame.generalPurpose[1], length);
                    if (source == nullptr) {
                        return core::Status::error(core::StatusCode::InvalidFormat,
                                                   symbol + " source is unreadable");
                    }
                    std::memmove(out, source, length);
                }
                frame.generalPurpose[0] = destination;
                return core::Status::ok();
            }
            if (symbol == "__strlcpy_chk" || symbol == "__strcpy_chk" ||
                symbol == "__strncpy_chk") {
                const uint64_t destination = frame.generalPurpose[0];
                std::string source;
                auto status = readGuestCString(frame, frame.generalPurpose[1],
                                               source, symbol);
                if (!status) return status;
                if (symbol == "__strcpy_chk") {
                    auto writeStatus = writeGuestValue(
                        frame, destination, source.c_str(), source.size() + 1, symbol);
                    if (!writeStatus) return writeStatus;
                    frame.generalPurpose[0] = destination;
                    return core::Status::ok();
                }
                if (symbol == "__strncpy_chk") {
                    const size_t length = static_cast<size_t>(frame.generalPurpose[2]);
                    auto* out = writableGuestBytes(frame, destination, length == 0 ? 1 : length);
                    if (out == nullptr) {
                        return core::Status::error(core::StatusCode::InvalidFormat,
                                                   "strncpy destination is unwritable");
                    }
                    std::memset(out, 0, length);
                    std::memcpy(out, source.data(), (std::min)(length, source.size()));
                    frame.generalPurpose[0] = destination;
                    return core::Status::ok();
                }
                const size_t capacity = static_cast<size_t>(frame.generalPurpose[2]);
                if (capacity == 0) {
                    frame.generalPurpose[0] = source.size();
                    return core::Status::ok();
                }
                auto* out = writableGuestBytes(frame, destination, capacity);
                if (out == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "strlcpy destination is unwritable");
                }
                const size_t copy = (std::min)(source.size(), capacity - 1);
                if (copy != 0) std::memcpy(out, source.data(), copy);
                out[copy] = 0;
                frame.generalPurpose[0] = source.size();
                return core::Status::ok();
            }
            if (symbol == "__sprintf_chk") {
                const uint64_t destination = frame.generalPurpose[0];
                std::string format;
                auto status = readGuestCString(frame, frame.generalPurpose[3],
                                               format, "__sprintf_chk format");
                if (!status) return status;
                auto writeStatus = writeGuestValue(
                    frame, destination, format.c_str(), format.size() + 1,
                    "__sprintf_chk destination");
                if (!writeStatus) return writeStatus;
                frame.generalPurpose[0] = format.size();
                return core::Status::ok();
            }
            if (symbol == "perror") {
                std::string text;
                if (frame.generalPurpose[0] != 0) {
                    (void)readGuestCString(frame, frame.generalPurpose[0], text, "perror");
                }
                if (!text.empty()) std::fprintf(stderr, "%s: ", text.c_str());
                std::fprintf(stderr, "error\n");
                std::fflush(stderr);
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "errx") {
                std::string format;
                (void)readGuestCString(frame, frame.generalPurpose[1], format, "errx format");
                std::fprintf(stderr, "%s\n", format.c_str());
                std::fflush(stderr);
                return fatalGuest("errx: " + format);
            }
            if (symbol == "getpid") return core::Status::ok();
            if (symbol == "getppid") {
                frame.generalPurpose[0] = 1;
                return core::Status::ok();
            }
            if (symbol == "getpgid") {
                frame.generalPurpose[0] = static_cast<uint64_t>(
                    static_cast<int64_t>(GetCurrentProcessId()));
                return core::Status::ok();
            }
            if (symbol == "getpagesize") {
                frame.generalPurpose[0] = 16384;
                return core::Status::ok();
            }
            if (symbol == "rand") {
                frame.generalPurpose[0] = static_cast<uint64_t>(std::rand());
                return core::Status::ok();
            }
            if (symbol == "arc4random_uniform") {
                const uint32_t bound = static_cast<uint32_t>(frame.generalPurpose[0]);
                std::random_device device;
                frame.generalPurpose[0] = bound == 0 ? 0 : device() % bound;
                return core::Status::ok();
            }
            if (symbol == "clock") {
                frame.generalPurpose[0] = static_cast<uint64_t>(
                    static_cast<int64_t>(std::clock()));
                return core::Status::ok();
            }
            if (symbol == "clock_gettime_nsec_np") {
                const int32_t clockId = static_cast<int32_t>(frame.generalPurpose[0]);
                uint64_t nanoseconds = 0;
                if (clockId == 0) {
                    const auto now = std::chrono::system_clock::now().time_since_epoch();
                    nanoseconds = static_cast<uint64_t>(
                        std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
                } else {
                    nanoseconds = monotonicNanoseconds();
                }
                frame.generalPurpose[0] = nanoseconds;
                return core::Status::ok();
            }
            if (symbol == "timespec_get") {
                const auto now = std::chrono::system_clock::now().time_since_epoch();
                const int64_t totalNanos = static_cast<int64_t>(
                    std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
                const int64_t seconds = totalNanos / 1000000000LL;
                const int64_t nanos = totalNanos % 1000000000LL;
                uint8_t spec[16] = {};
                writeLittle64(spec, 0, static_cast<uint64_t>(seconds));
                writeLittle64(spec, 8, static_cast<uint64_t>(nanos));
                auto status = writeGuestValue(frame, frame.generalPurpose[0], spec,
                                              sizeof(spec), "timespec_get");
                if (!status) return status;
                frame.generalPurpose[0] = frame.generalPurpose[1];
                return core::Status::ok();
            }
            if (symbol == "lldiv") {
                const int64_t numerator = static_cast<int64_t>(frame.generalPurpose[0]);
                const int64_t denominator = static_cast<int64_t>(frame.generalPurpose[1]);
                frame.generalPurpose[0] = denominator == 0 ? 0 :
                    static_cast<uint64_t>(numerator / denominator);
                frame.generalPurpose[1] = denominator == 0 ? 0 :
                    static_cast<uint64_t>(numerator % denominator);
                return core::Status::ok();
            }
            if (symbol == "usleep") {
                const uint64_t micros = frame.generalPurpose[0];
                std::this_thread::sleep_for(std::chrono::microseconds(micros));
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "alarm") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "umask") {
                const int previous = _umask(static_cast<int>(frame.generalPurpose[0]));
                frame.generalPurpose[0] = static_cast<uint64_t>(static_cast<int64_t>(previous));
                return core::Status::ok();
            }
            if (symbol == "getrlimit") {
                const uint64_t resource = frame.generalPurpose[0];
                uint64_t current = 256;
                uint64_t maximum = 4096;
                if (resource == 3) { current = 8ULL * 1024 * 1024; maximum = current; }
                else if (resource == 5) { current = ~uint64_t{0}; maximum = current; }
                uint8_t limits[16] = {};
                writeLittle64(limits, 0, current);
                writeLittle64(limits, 8, maximum);
                auto status = writeGuestValue(frame, frame.generalPurpose[1], limits,
                                              sizeof(limits), "getrlimit");
                if (!status) return status;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "setrlimit") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "getrusage") {
                std::array<uint8_t, 144> usage{};
                auto status = writeGuestValue(frame, frame.generalPurpose[1], usage.data(),
                                              usage.size(), "getrusage");
                if (!status) return status;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "setpriority") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "system") {
                setDarwinErrno(state, kDarwinENOSYS);
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol == "popen") {
                setDarwinErrno(state, kDarwinENOSYS);
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "pclose") {
                setDarwinErrno(state, kDarwinECHILD);
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol == "getopt_long_only") {
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }

            // ---- environment -------------------------------------------------
            if (symbol == "setenv" || symbol == "unsetenv") {
                std::string name;
                auto status = readGuestCString(frame, frame.generalPurpose[0],
                                               name, symbol + " name");
                if (!status) return status;
                if (name.empty() || name.find('=') != std::string::npos) {
                    setDarwinErrno(state, kDarwinEINVAL);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                if (symbol == "unsetenv") {
                    status = state->environment.erase(name);
                    if (!status) return status;
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                std::string value;
                status = readGuestCString(frame, frame.generalPurpose[1], value,
                                          "setenv value");
                if (!status) return status;
                bool changed = false;
                status = state->environment.assign(name, value,
                                                   frame.generalPurpose[2] != 0,
                                                   changed);
                if (!status) return status;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }

            // ---- password entries -------------------------------------------
            if (symbol == "getpwuid" || symbol == "getpwnam") {
                uint32_t uid = 0;
                bool valid = true;
                if (symbol == "getpwnam") {
                    std::string name;
                    auto status = readGuestCString(frame, frame.generalPurpose[0],
                                                   name, "getpwnam");
                    if (!status) return status;
                    if (name == "root") uid = 0;
                    else if (name == "mobile") uid = kDarwinInteractiveUid;
                    else valid = false;
                } else {
                    uid = static_cast<uint32_t>(frame.generalPurpose[0]);
                    if (uid != 0 && uid != kDarwinInteractiveUid) valid = false;
                }
                if (!valid) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const std::string key = uid == 0 ? "passwd_root" : "passwd_mobile";
                const uint64_t block = providerGuestDataSlot(state, key, 512);
                if (block == 0) { frame.generalPurpose[0] = 0; return core::Status::ok(); }
                std::memset(reinterpret_cast<void*>(block), 0, 512);
                auto* bytes = reinterpret_cast<uint8_t*>(block);
                const std::string name = uid == 0 ? "root" : "mobile";
                const std::string gecos = uid == 0 ? "System Administrator" : "Mobile User";
                const std::string home = guestHomeDirectory(state);
                const std::string shell = "/bin/zsh";
                size_t cursor = 72;
                auto place = [&](const std::string& text, uint64_t& out) {
                    if (cursor + text.size() + 1 > 512) return false;
                    std::memcpy(bytes + cursor, text.c_str(), text.size() + 1);
                    out = block + cursor;
                    cursor += text.size() + 1;
                    return true;
                };
                uint64_t namePtr = 0, passwdPtr = 0, classPtr = 0, gecosPtr = 0;
                uint64_t dirPtr = 0, shellPtr = 0;
                if (!place(name, namePtr) || !place("*", passwdPtr) ||
                    !place("", classPtr) || !place(gecos, gecosPtr) ||
                    !place(home, dirPtr) || !place(shell, shellPtr)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                writeLittle64(bytes, 0, namePtr);
                writeLittle64(bytes, 8, passwdPtr);
                writeLittle32(bytes, 16, uid);
                writeLittle32(bytes, 20, kDarwinInteractiveGid);
                writeLittle64(bytes, 32, classPtr);
                writeLittle64(bytes, 40, gecosPtr);
                writeLittle64(bytes, 48, dirPtr);
                writeLittle64(bytes, 56, shellPtr);
                frame.generalPurpose[0] = block;
                return core::Status::ok();
            }
            if (symbol == "getlogin" || symbol == "getpass") {
                const std::string text = symbol == "getlogin" ? "mobile" : "";
                uint64_t address = 0;
                auto status = state->returnArena.store(text, address);
                if (!status) return status;
                frame.generalPurpose[0] = address;
                return core::Status::ok();
            }
            if (symbol == "gethostuuid") {
                const uint8_t zeros[16] = {};
                auto status = writeGuestValue(frame, frame.generalPurpose[0], zeros,
                                              sizeof(zeros), "gethostuuid");
                if (!status) return status;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "uuid_generate") {
                uint8_t bytes[16] = {};
                std::random_device device;
                for (size_t index = 0; index < 16; ++index) {
                    bytes[index] = static_cast<uint8_t>(device());
                }
                bytes[6] = static_cast<uint8_t>((bytes[6] & 0x0F) | 0x40);
                bytes[8] = static_cast<uint8_t>((bytes[8] & 0x3F) | 0x80);
                auto status = writeGuestValue(frame, frame.generalPurpose[0], bytes,
                                              sizeof(bytes), "uuid_generate");
                if (!status) return status;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "uuid_unparse_upper") {
                const auto* uuidBytes = readableGuestBytes(
                    frame, frame.generalPurpose[0], 16);
                if (uuidBytes == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "uuid_unparse_upper input is unreadable");
                }
                char formatted[37];
                std::snprintf(formatted, sizeof(formatted),
                    "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X",
                    uuidBytes[0], uuidBytes[1], uuidBytes[2], uuidBytes[3],
                    uuidBytes[4], uuidBytes[5], uuidBytes[6], uuidBytes[7],
                    uuidBytes[8], uuidBytes[9], uuidBytes[10], uuidBytes[11],
                    uuidBytes[12], uuidBytes[13], uuidBytes[14], uuidBytes[15]);
                auto status = writeGuestValue(frame, frame.generalPurpose[1],
                                              formatted, sizeof(formatted),
                                              "uuid_unparse_upper output");
                if (!status) return status;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "localtime") {
                const auto* timeBytes = readableGuestBytes(
                    frame, frame.generalPurpose[0], sizeof(int64_t));
                if (timeBytes == nullptr) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                int64_t seconds = 0;
                std::memcpy(&seconds, timeBytes, sizeof(seconds));
                struct tm host{};
                __time64_t hostTime = static_cast<__time64_t>(seconds);
                if (_localtime64_s(&host, &hostTime) != 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const uint64_t slot = providerGuestDataSlot(state, "localtime_tm", 56);
                if (slot == 0) { frame.generalPurpose[0] = 0; return core::Status::ok(); }
                const int32_t fields[9] = {host.tm_sec, host.tm_min, host.tm_hour,
                    host.tm_mday, host.tm_mon, host.tm_year, host.tm_wday,
                    host.tm_yday, host.tm_isdst};
                const int64_t gmtoff = tmWallSeconds(fields) - seconds;
                const uint64_t zoneSlot = ensureTimeZoneNamesSlot(state);
                const uint64_t zoneAddress = zoneSlot == 0 ? 0 : zoneSlot + 8;
                auto status = writeDarwinTm(frame, slot, host, gmtoff, zoneAddress);
                if (!status) return status;
                frame.generalPurpose[0] = slot;
                return core::Status::ok();
            }

            // ---- temp files --------------------------------------------------
            if (symbol == "mkstemp" || symbol == "mkstemps" ||
                symbol == "mkostemp" || symbol == "mkdtemp") {
                const bool directory = symbol == "mkdtemp";
                size_t suffix = 0;
                if (symbol == "mkstemps") suffix = static_cast<size_t>(frame.generalPurpose[1]);
                uint64_t result = 0;
                auto status = guestMakeTempEntry(frame, state, frame.generalPurpose[0],
                                                 suffix, directory, 0, result, symbol.c_str());
                if (!status) return status;
                frame.generalPurpose[0] = result;
                return core::Status::ok();
            }
            if (symbol == "flock") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "lchmod") {
                std::string path;
                auto status = readGuestCString(frame, frame.generalPurpose[0],
                                               path, "lchmod path");
                if (!status) return status;
                frame.generalPurpose[0] = _chmod(
                    path.c_str(), static_cast<int>(frame.generalPurpose[1])) == 0
                    ? 0 : ~uint64_t{0};
                if (frame.generalPurpose[0] == ~uint64_t{0})
                    setDarwinErrno(state, darwinErrnoFromHost(errno));
                return core::Status::ok();
            }
            if (symbol == "fchown") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "mkfifo") {
                setDarwinErrno(state, kDarwinENOSYS);
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol == "shm_open" || symbol == "shm_unlink") {
                setDarwinErrno(state, kDarwinENOSYS);
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol == "msync") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "sendfile") {
                setDarwinErrno(state, kDarwinENOSYS);
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol == "fstatfs") {
                std::array<uint8_t, 2168> buffer{};
                writeLittle64(buffer.data(), 0, 0);
                auto status = writeGuestValue(frame, frame.generalPurpose[1], buffer.data(),
                                              buffer.size(), "fstatfs");
                if (!status) return status;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "futimes") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "openpty") {
                setDarwinErrno(state, kDarwinENOSYS);
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol == "tcgetattr" || symbol == "tcsetattr") {
                setDarwinErrno(state, kDarwinENOTTY);
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol == "pwrite") {
                const int descriptor = static_cast<int>(frame.generalPurpose[0]);
                const uint64_t buffer = frame.generalPurpose[1];
                const size_t count = static_cast<size_t>(frame.generalPurpose[2]);
                const int64_t offset = static_cast<int64_t>(frame.generalPurpose[3]);
                std::vector<uint8_t> data;
                auto status = copyGuestBytes(frame, buffer, count, data, "pwrite buffer");
                if (!status) return status;
                const int64_t saved = _lseeki64(descriptor, 0, SEEK_CUR);
                if (saved >= 0) _lseeki64(descriptor, offset, SEEK_SET);
                const int written = count == 0 ? 0 : _write(
                    descriptor, data.data(),
                    static_cast<unsigned int>((std::min)(count, static_cast<size_t>(INT_MAX))));
                if (saved >= 0) _lseeki64(descriptor, saved, SEEK_SET);
                frame.generalPurpose[0] = written < 0 ? ~uint64_t{0}
                    : static_cast<uint64_t>(written);
                if (written < 0) setDarwinErrno(state, darwinErrnoFromHost(errno));
                return core::Status::ok();
            }
            if (symbol == "writev") {
                const int descriptor = static_cast<int>(frame.generalPurpose[0]);
                const uint64_t iov = frame.generalPurpose[1];
                const int iovCount = static_cast<int>(frame.generalPurpose[2]);
                int64_t total = 0;
                for (int index = 0; index < iovCount; ++index) {
                    const auto* entry = readableGuestBytes(
                        frame, iov + static_cast<uint64_t>(index) * 16, 16);
                    if (entry == nullptr) {
                        return core::Status::error(core::StatusCode::InvalidFormat,
                                                   "writev iovec is unreadable");
                    }
                    uint64_t base = 0, length = 0;
                    std::memcpy(&base, entry, 8);
                    std::memcpy(&length, entry + 8, 8);
                    std::vector<uint8_t> data;
                    auto status = copyGuestBytes(frame, base, static_cast<size_t>(length),
                                                 data, "writev buffer");
                    if (!status) return status;
                    const int written = data.empty() ? 0 : _write(
                        descriptor, data.data(),
                        static_cast<unsigned int>((std::min)(data.size(),
                                                             static_cast<size_t>(INT_MAX))));
                    if (written < 0) {
                        setDarwinErrno(state, darwinErrnoFromHost(errno));
                        frame.generalPurpose[0] = total > 0 ? static_cast<uint64_t>(total)
                                                            : ~uint64_t{0};
                        return core::Status::ok();
                    }
                    total += written;
                }
                frame.generalPurpose[0] = static_cast<uint64_t>(total);
                return core::Status::ok();
            }
            if (symbol == "fgetln") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }

            // ---- qsort / mergesort with guest callbacks ----------------------
            if (symbol == "qsort_r") {
                auto status = guestSortArray(state, frame,
                    frame.generalPurpose[0], static_cast<size_t>(frame.generalPurpose[1]),
                    static_cast<size_t>(frame.generalPurpose[2]),
                    frame.generalPurpose[4], frame.generalPurpose[3],
                    GuestSortMode::WithContext);
                if (!status) return status;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "qsort_b" || symbol == "mergesort_b") {
                auto status = guestSortArray(state, frame,
                    frame.generalPurpose[0], static_cast<size_t>(frame.generalPurpose[1]),
                    static_cast<size_t>(frame.generalPurpose[2]),
                    frame.generalPurpose[3], 0, GuestSortMode::Block);
                if (!status) return status;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "mergesort") {
                auto status = guestSortArray(state, frame,
                    frame.generalPurpose[0], static_cast<size_t>(frame.generalPurpose[1]),
                    static_cast<size_t>(frame.generalPurpose[2]),
                    frame.generalPurpose[3], 0, GuestSortMode::Plain);
                if (!status) return status;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }

            // ---- crypto (CommonCrypto) --------------------------------------
            if (symbol == "CCRandomGenerateBytes") {
                const size_t count = static_cast<size_t>(frame.generalPurpose[1]);
                if (count != 0) {
                    auto* out = writableGuestBytes(frame, frame.generalPurpose[0], count);
                    if (out == nullptr) {
                        return core::Status::error(core::StatusCode::InvalidFormat,
                                                   "CCRandomGenerateBytes buffer is unmapped");
                    }
                    std::random_device device;
                    for (size_t index = 0; index < count; ++index) {
                        out[index] = static_cast<uint8_t>(device() & 0xFF);
                    }
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "CCKDFParametersDestroy") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol.starts_with("ccec") || symbol.starts_with("ccrng") ||
                symbol.starts_with("ccscrypt")) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "cc_clear") {
                const size_t count = static_cast<size_t>(frame.generalPurpose[0]);
                const uint64_t destination = frame.generalPurpose[1];
                if (count != 0 && count <= (1U << 20) && destination != 0) {
                    auto* bytes = writableGuestBytes(frame, destination, count);
                    if (bytes != nullptr) {
                        std::memset(bytes, 0, count);
                    }
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "cc_cmp_safe") {
                const size_t count = static_cast<size_t>(frame.generalPurpose[0]);
                uint8_t equal = 1;
                if (count != 0 && count <= (1U << 20)) {
                    const auto* lhs = readableGuestBytes(frame, frame.generalPurpose[1], count);
                    const auto* rhs = readableGuestBytes(frame, frame.generalPurpose[2], count);
                    if (lhs == nullptr || rhs == nullptr) {
                        frame.generalPurpose[0] = 1;
                        return core::Status::ok();
                    }
                    uint8_t diff = 0;
                    for (size_t index = 0; index < count; ++index) {
                        diff |= static_cast<uint8_t>(lhs[index] ^ rhs[index]);
                    }
                    equal = diff == 0 ? 1 : 0;
                }
                frame.generalPurpose[0] = equal ? 0U : 1U;
                return core::Status::ok();
            }
            if (symbol.starts_with("cc") || symbol == "map_to_curve_sswu") {
                // Remaining libcorecrypto entry points (digest/mode helpers,
                // curve contexts, etc.) are not individually bridged yet.
                // Claim them with a fail-closed zero result so fixups resolve.
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol.starts_with("CC")) {
                auto digestAlgorithm = [&](const std::string& name)
                    -> std::pair<const wchar_t*, ULONG> {
                    if (name.find("MD5") != std::string::npos)
                        return {BCRYPT_MD5_ALGORITHM, 16};
                    if (name.find("SHA256") != std::string::npos)
                        return {BCRYPT_SHA256_ALGORITHM, 32};
                    if (name.find("SHA512") != std::string::npos)
                        return {BCRYPT_SHA512_ALGORITHM, 64};
                    if (name.find("SHA384") != std::string::npos)
                        return {BCRYPT_SHA384_ALGORITHM, 48};
                    return {BCRYPT_SHA1_ALGORITHM, 20};
                };
                const auto [algorithm, digestLength] = digestAlgorithm(symbol);
                if (symbol == "CC_MD5" || symbol == "CC_SHA1" ||
                    symbol == "CC_SHA256" || symbol == "CC_SHA384" ||
                    symbol == "CC_SHA512") {
                    const size_t length = static_cast<size_t>(
                        static_cast<uint32_t>(frame.generalPurpose[1]));
                    std::vector<uint8_t> data;
                    auto status = copyGuestBytes(frame, frame.generalPurpose[0],
                                                 length, data, "CommonCrypto input");
                    if (!status) return status;
                    uint8_t digest[64] = {};
                    if (!bcryptHash(algorithm, data.data(), data.size(),
                                    digest, digestLength)) {
                        frame.generalPurpose[0] = 0;
                        return core::Status::ok();
                    }
                    status = writeGuestValue(frame, frame.generalPurpose[2], digest,
                                             digestLength, "CommonCrypto digest");
                    if (!status) return status;
                    frame.generalPurpose[0] = frame.generalPurpose[2];
                    return core::Status::ok();
                }
                if (symbol.ends_with("_Init")) {
                    const uint64_t context = frame.generalPurpose[0];
                    std::lock_guard lock(providerCryptoState().mutex);
                    providerCryptoState().pending[context] = {};
                    frame.generalPurpose[0] = 1;
                    return core::Status::ok();
                }
                if (symbol.ends_with("_Update")) {
                    const uint64_t context = frame.generalPurpose[0];
                    const size_t length = static_cast<size_t>(
                        static_cast<uint32_t>(frame.generalPurpose[2]));
                    std::vector<uint8_t> data;
                    auto status = copyGuestBytes(frame, frame.generalPurpose[1],
                                                 length, data, "CommonCrypto update");
                    if (!status) return status;
                    std::lock_guard lock(providerCryptoState().mutex);
                    auto& pending = providerCryptoState().pending[context];
                    pending.insert(pending.end(), data.begin(), data.end());
                    frame.generalPurpose[0] = 1;
                    return core::Status::ok();
                }
                if (symbol.ends_with("_Final")) {
                    const uint64_t digestBuffer = frame.generalPurpose[0];
                    const uint64_t context = frame.generalPurpose[1];
                    std::vector<uint8_t> data;
                    {
                        std::lock_guard lock(providerCryptoState().mutex);
                        const auto found = providerCryptoState().pending.find(context);
                        if (found != providerCryptoState().pending.end()) {
                            data = std::move(found->second);
                            providerCryptoState().pending.erase(found);
                        }
                    }
                    uint8_t digest[64] = {};
                    if (!bcryptHash(algorithm, data.data(), data.size(),
                                    digest, digestLength)) {
                        frame.generalPurpose[0] = 0;
                        return core::Status::ok();
                    }
                    auto status = writeGuestValue(frame, digestBuffer, digest,
                                                  digestLength, "CommonCrypto final");
                    if (!status) return status;
                    frame.generalPurpose[0] = 1;
                    return core::Status::ok();
                }
                // Other CommonCrypto entry points (CCCryptor*, CCDeriveKey,
                // CCKDFParameters*) fail closed with kCCUnimplemented.
                frame.generalPurpose[0] = static_cast<uint64_t>(
                    static_cast<int64_t>(-4305));
                return core::Status::ok();
            }

            // ---- pthreads ----------------------------------------------------
            if (symbol == "pthread_equal") {
                frame.generalPurpose[0] = frame.generalPurpose[0] == frame.generalPurpose[1]
                    ? 1U : 0U;
                return core::Status::ok();
            }
            if (symbol == "pthread_key_delete") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "pthread_fchdir_np") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "pthread_getname_np") {
                if (frame.generalPurpose[1] != 0 && frame.generalPurpose[2] != 0) {
                    auto* out = writableGuestBytes(frame, frame.generalPurpose[1], 1);
                    if (out != nullptr) out[0] = 0;
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "pthread_yield_np") {
                std::this_thread::yield();
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "pthread_get_qos_class_np") {
                if (frame.generalPurpose[1] != 0) {
                    uint32_t qos = 0;
                    (void)writeGuestValue(frame, frame.generalPurpose[1], &qos,
                                          sizeof(qos), symbol);
                }
                if (frame.generalPurpose[2] != 0) {
                    int32_t priority = 0;
                    (void)writeGuestValue(frame, frame.generalPurpose[2], &priority,
                                          sizeof(priority), symbol);
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "readdir_r") {
                const uint64_t stream = frame.generalPurpose[0];
                const uint64_t entryAddress = frame.generalPurpose[1];
                const uint64_t resultAddress = frame.generalPurpose[2];
                if (resultAddress != 0) {
                    uint64_t value = 0;
                    (void)writeGuestValue(frame, resultAddress, &value,
                                          sizeof(value), symbol);
                }
                (void)stream;
                (void)entryAddress;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "pthread_attr_getschedparam") {
                uint8_t param[16] = {};
                auto status = writeGuestValue(frame, frame.generalPurpose[1], param,
                                              sizeof(param), "pthread_attr_getschedparam");
                if (!status) return status;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "pthread_cond_signal_thread_np") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "pthread_mutexattr_setpshared") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "pthread_qos_max_parallelism") {
                frame.generalPurpose[0] = 1;
                return core::Status::ok();
            }
            if (symbol == "pthread_once") {
                const uint64_t control = frame.generalPurpose[0];
                const auto* done = readableGuestBytes(frame, control, 4);
                if (done == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "pthread_once control is unreadable");
                }
                uint32_t value = 0;
                std::memcpy(&value, done, 4);
                if (value != 0) { frame.generalPurpose[0] = 0; return core::Status::ok(); }
                const uint64_t init = frame.generalPurpose[1];
                std::array<uint64_t, 8> noArgs{};
                uint64_t result = 0;
                auto status = init == 0 ? core::Status::ok()
                    : invokeWin32GuestFunctionArgs(state, init, noArgs, 0, result);
                if (!status) return status;
                auto doneWrite = writeGuestValue(frame, control, &value, 4,
                                                 "pthread_once control");
                (void)doneWrite;
                uint32_t one = 1;
                (void)writeGuestValue(frame, control, &one, 4, "pthread_once control");
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }

            // ---- signals -----------------------------------------------------
            if (symbol == "sigemptyset" || symbol == "sigfillset") {
                const uint32_t mask = symbol == "sigfillset" ? ~uint32_t{0} : 0U;
                auto status = writeGuestValue(frame, frame.generalPurpose[0], &mask,
                                              sizeof(mask), symbol);
                if (!status) return status;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "sigdelset") {
                auto* slot = writableGuestBytes(frame, frame.generalPurpose[0], 4);
                if (slot == nullptr) return invalidGuestMemory("sigdelset");
                uint32_t mask = 0;
                std::memcpy(&mask, slot, 4);
                const uint32_t bit = static_cast<uint32_t>(frame.generalPurpose[1]);
                if (bit > 0 && bit < 32) mask &= ~(1u << (bit - 1));
                std::memcpy(slot, &mask, 4);
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "sigprocmask" || symbol == "pthread_sigmask") {
                if (frame.generalPurpose[2] != 0) {
                    uint32_t zero = 0;
                    auto status = writeGuestValue(frame, frame.generalPurpose[2], &zero,
                                                  sizeof(zero), symbol);
                    if (!status) return status;
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "sigwait") {
                frame.generalPurpose[0] = kDarwinEINVAL;
                return core::Status::ok();
            }
            if (symbol == "kill") {
                setDarwinErrno(state, kDarwinEPERM);
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }

            // ---- posix_spawn attributes and actions --------------------------
            if (symbol.starts_with("posix_spawn_file_actions_") ||
                symbol.starts_with("posix_spawnattr_") ||
                symbol == "posix_spawnp" ||
                symbol == "responsibility_spawnattrs_setdisclaim") {
                if (symbol == "posix_spawn_file_actions_init" ||
                    symbol == "posix_spawn_file_actions_destroy" ||
                    symbol == "posix_spawnattr_init" ||
                    symbol == "posix_spawnattr_destroy") {
                    if (symbol.ends_with("_init") && frame.generalPurpose[0] != 0) {
                        uint64_t zero = 0;
                        if (writableGuestBytes(frame, frame.generalPurpose[0], 8) != nullptr) {
                            (void)writeGuestValue(frame, frame.generalPurpose[0], &zero,
                                                  sizeof(zero), symbol);
                        }
                    }
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                if (symbol == "posix_spawnp") {
                    frame.generalPurpose[0] = kDarwinENOSYS;
                    return core::Status::ok();
                }
                if (symbol == "posix_spawnattr_getflags") {
                    if (frame.generalPurpose[1] != 0) {
                        uint16_t flags = 0;
                        auto status = writeGuestValue(frame, frame.generalPurpose[1], &flags,
                                                      sizeof(flags), symbol);
                        if (!status) return status;
                    }
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }

            // ---- mach / kernel / notify / sandbox ----------------------------
            if (symbol == "mach_continuous_time" ||
                symbol == "mach_continuous_approximate_time") {
                frame.generalPurpose[0] = monotonicNanoseconds();
                return core::Status::ok();
            }
            if (symbol == "mach_wait_until") {
                const uint64_t deadline = frame.generalPurpose[0];
                const uint64_t now = monotonicNanoseconds();
                if (deadline > now) {
                    std::this_thread::sleep_for(std::chrono::nanoseconds(deadline - now));
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "mach_msg_destroy") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "mig_deallocate") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "mach_get_times" || symbol == "mach_memory_info" ||
                symbol == "mach_vm_page_range_query" ||
                symbol == "mach_vm_purgable_control" ||
                symbol == "mach_vm_copy" || symbol == "mach_vm_region" ||
                symbol == "mach_vm_remap" || symbol == "mach_msg" ||
                symbol == "mach_port_extract_right" || symbol == "mach_port_names" ||
                symbol == "mach_port_request_notification" ||
                symbol == "mach_ports_lookup" || symbol == "mach_ports_register" ||
                symbol == "vm_allocate" || symbol == "task_for_pid" ||
                symbol == "task_name_for_pid" ||
                symbol == "task_create_identity_token" ||
                symbol == "task_get_special_port" ||
                symbol == "task_get_exception_ports" ||
                symbol == "task_generate_corpse" || symbol == "task_suspend" ||
                symbol == "thread_policy_set" ||
                symbol == "host_processor_info" || symbol == "host_statistics" ||
                symbol == "host_statistics64" || symbol == "rootless_allows_task_for_pid" ||
                symbol == "coalition_info_resource_usage" ||
                symbol == "memorystatus_control" || symbol == "kdebug_trace" ||
                symbol == "ledger" || symbol == "csops_audittoken" ||
                symbol == "csr_check") {
                frame.generalPurpose[0] = symbol == "csops_audittoken" ||
                    symbol == "rootless_allows_task_for_pid" ? 0U : 5U;
                return core::Status::ok();
            }
            if (symbol == "proc_pid_rusage" || symbol == "proc_get_dirty" ||
                symbol == "proc_regionfilename" || symbol == "proc_list_uptrs" ||
                symbol == "proc_listallpids" || symbol == "proc_pidfdinfo") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "notify_post" || symbol == "notify_cancel" ||
                symbol == "notify_set_state" || symbol == "notify_register_check" ||
                symbol == "notify_register_dispatch") {
                if ((symbol == "notify_register_check" ||
                     symbol == "notify_register_dispatch") &&
                    frame.generalPurpose[1] != 0) {
                    uint32_t token = 0;
                    auto status = writeGuestValue(frame, frame.generalPurpose[1], &token,
                                                  sizeof(token), symbol);
                    if (!status) return status;
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "notify_get_state") {
                if (frame.generalPurpose[1] != 0) {
                    uint64_t stateValue = 0;
                    auto status = writeGuestValue(frame, frame.generalPurpose[1],
                                                  &stateValue, sizeof(stateValue), symbol);
                    if (!status) return status;
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol.starts_with("sandbox_") || symbol.starts_with("container_")) {
                if (symbol == "container_query_create") {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                if (symbol == "sandbox_extension_consume") {
                    setDarwinErrno(state, kDarwinEPERM);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                if (symbol == "sandbox_container_path_for_pid" ||
                    symbol == "sandbox_extension_issue_file" ||
                    symbol == "sandbox_extension_issue_file_to_process" ||
                    symbol == "sandbox_extension_release") {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                if (symbol == "container_query_get_single_result" ||
                    symbol == "container_query_get_last_error" ||
                    symbol == "container_error_copy_unlocalized_description") {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "os_unfair_lock_trylock") {
                const uint64_t address = frame.generalPurpose[0];
                bool locked = false;
                if (address != 0) {
                    std::shared_ptr<std::mutex> mutex;
                    {
                        std::lock_guard lock(state->mutex);
                        auto& slot = state->unfairLocks[address];
                        if (!slot) slot = std::make_shared<std::mutex>();
                        mutex = slot;
                    }
                    locked = mutex->try_lock();
                }
                frame.generalPurpose[0] = locked ? 1U : 0U;
                return core::Status::ok();
            }
            if (symbol == "os_unfair_lock_lock_with_options") {
                const uint64_t address = frame.generalPurpose[0];
                if (address != 0) {
                    std::shared_ptr<std::mutex> mutex;
                    {
                        std::lock_guard lock(state->mutex);
                        auto& slot = state->unfairLocks[address];
                        if (!slot) slot = std::make_shared<std::mutex>();
                        mutex = slot;
                    }
                    mutex->lock();
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "os_unfair_lock_assert_not_owner") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "os_transaction_create") {
                frame.generalPurpose[0] = allocateDispatchToken(state);
                return core::Status::ok();
            }
            if (symbol == "os_transaction_copy_description") {
                uint64_t address = 0;
                auto status = state->returnArena.store("Mosaic os_transaction", address);
                if (!status) return status;
                frame.generalPurpose[0] = address;
                return core::Status::ok();
            }
            if (symbol == "_os_feature_enabled_impl") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "turn_on_stack_logging" || symbol == "turn_off_stack_logging" ||
                symbol == "kdebug_trace" || symbol == "sys_icache_invalidate") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "backtrace_async" || symbol == "backtrace_image_offsets" ||
                symbol == "backtrace_symbols") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "responsibility_get_responsible_for_pid") {
                if (frame.generalPurpose[1] != 0) {
                    const int32_t pid = static_cast<int32_t>(frame.generalPurpose[0]);
                    auto status = writeGuestValue(frame, frame.generalPurpose[1], &pid,
                                                  sizeof(pid), symbol);
                    if (!status) return status;
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "launch_service_stats_disable" ||
                symbol == "launch_service_stats_enable" ||
                symbol == "_launch_service_stats_copy_impl") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "sysctlnametomib") {
                setDarwinErrno(state, kDarwinENOTSUP);
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol == "macho_arch_name_for_cpu_type" ||
                symbol == "macho_arch_name_for_mach_header") {
                uint64_t address = 0;
                auto status = state->returnArena.store("arm64", address);
                if (!status) return status;
                frame.generalPurpose[0] = address;
                return core::Status::ok();
            }
            if (symbol == "macho_cpu_type_for_arch_name") {
                std::string name;
                auto status = readGuestCString(frame, frame.generalPurpose[0], name,
                                               "macho_cpu_type_for_arch_name");
                if (!status) return status;
                frame.generalPurpose[0] = name == "arm64" || name == "arm64e"
                    ? 0x0100000cU : 0U;
                return core::Status::ok();
            }
            if (symbol == "NXGetArchInfoFromCpuType") {
                const uint32_t cpuType = static_cast<uint32_t>(frame.generalPurpose[0]);
                if (cpuType != 0x0100000cU) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const uint64_t block = providerGuestDataSlot(state, "NXArchInfo", 48);
                if (block == 0) { frame.generalPurpose[0] = 0; return core::Status::ok(); }
                const uint64_t name = providerGuestString(state, "NXArchInfo_name", "arm64");
                const uint64_t description = providerGuestString(
                    state, "NXArchInfo_desc", "ARM64");
                auto* bytes = reinterpret_cast<uint8_t*>(block);
                writeLittle64(bytes, 0, name);
                writeLittle64(bytes, 8, description);
                writeLittle32(bytes, 16, 0x0100000cU);
                writeLittle32(bytes, 20, 0);
                writeLittle32(bytes, 24, 1);  // NX_LittleEndian
                frame.generalPurpose[0] = block;
                return core::Status::ok();
            }
            if (symbol == "swap_fat_arch" || symbol == "swap_fat_arch_64") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "dyld_image_header_containing_address") {
                Win32GuestDynamicLoader loader;
                auto status = state->dynamicLinker.snapshot(loader);
                if (!status) return status;
                uint64_t found = 0;
                if (loader.addressInfo) {
                    Win32GuestAddressInfo info;
                    if (loader.addressInfo(frame.generalPurpose[0], info)) {
                        found = info.imageBase;
                    }
                }
                frame.generalPurpose[0] = found;
                return core::Status::ok();
            }
            if (symbol == "_dyld_register_func_for_add_image") {
                const uint64_t callback = frame.generalPurpose[0];
                if (callback != 0) {
                    std::vector<uint64_t> existing;
                    {
                        std::lock_guard lock(dyldAddImageRegistry().mutex);
                        const auto& callbacks = dyldAddImageRegistry().callbacks;
                        if (std::find(callbacks.begin(), callbacks.end(), callback) ==
                            callbacks.end()) {
                            dyldAddImageRegistry().callbacks.push_back(callback);
                        }
                    }
                    Win32GuestDynamicLoader loader;
                    auto status = state->dynamicLinker.snapshot(loader);
                    if (!status) return status;
                    if (loader.imageCount && loader.imageHeader) {
                        const size_t count = loader.imageCount();
                        for (size_t index = 0; index < count; ++index) {
                            std::array<uint64_t, 8> arguments{};
                            arguments[0] = loader.imageHeader(index);
                            arguments[1] = loader.imageSlide
                                ? loader.imageSlide(index) : 0;
                            uint64_t result = 0;
                            auto callStatus = invokeWin32GuestFunctionArgs(
                                state, callback, arguments, 2, result);
                            if (!callStatus) return callStatus;
                        }
                    }
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "malloc_get_all_zones") {
                if (frame.generalPurpose[2] != 0) {
                    uint64_t zero = 0;
                    auto status = writeGuestValue(frame, frame.generalPurpose[2], &zero,
                                                  sizeof(zero), symbol);
                    if (!status) return status;
                }
                if (frame.generalPurpose[3] != 0) {
                    uint32_t zero = 0;
                    auto status = writeGuestValue(frame, frame.generalPurpose[3], &zero,
                                                  sizeof(zero), symbol);
                    if (!status) return status;
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "malloc_zone_unregister") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "malloc_zone_statistics") {
                uint8_t stats[64] = {};
                auto status = writeGuestValue(frame, frame.generalPurpose[1], stats,
                                              sizeof(stats), symbol);
                if (!status) return status;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "reallocf") {
                const uint64_t address = frame.generalPurpose[0];
                const size_t size = static_cast<size_t>(frame.generalPurpose[1]);
                frame.generalPurpose[0] = reinterpret_cast<uint64_t>(
                    std::realloc(reinterpret_cast<void*>(address), size));
                return core::Status::ok();
            }
            if (symbol == "lchmod" || symbol == "msync" || symbol == "flock" ||
                symbol == "fchown" || symbol == "futimes") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "regcomp") {
                frame.generalPurpose[0] = 2;  // REG_BADPAT
                return core::Status::ok();
            }
            if (symbol == "regexec") {
                frame.generalPurpose[0] = 1;  // REG_NOMATCH
                return core::Status::ok();
            }
            if (symbol == "regerror" || symbol == "regfree") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "fnmatch") {
                frame.generalPurpose[0] = 1;  // FNM_NOMATCH
                return core::Status::ok();
            }
            if (symbol == "kqueue" || symbol == "kevent" || symbol == "ffsctl" ||
                symbol == "unmount") {
                if (symbol == "unmount") {
                    setDarwinErrno(state, kDarwinENOSYS);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                if (symbol == "kevent" || symbol == "kqueue") {
                    setDarwinErrno(state, kDarwinENOSYS);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol == "waitid" || symbol == "wait") {
                setDarwinErrno(state, kDarwinECHILD);
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol == "execv") {
                setDarwinErrno(state, kDarwinENOENT);
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }

            // ---- networking (conservative Win32 fallback) --------------------
            if (symbol == "inet_ntop") {
                const int family = static_cast<int>(frame.generalPurpose[0]);
                const auto* source = readableGuestBytes(
                    frame, frame.generalPurpose[1], family == 10 ? 16 : 4);
                if (source == nullptr) {
                    setDarwinErrno(state, kDarwinEFAULT);
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                char text[64] = {};
                if (family == 2) {
                    std::snprintf(text, sizeof(text), "%u.%u.%u.%u",
                                  source[0], source[1], source[2], source[3]);
                } else {
                    char* cursor = text;
                    for (int group = 0; group < 8; ++group) {
                        uint16_t value = 0;
                        std::memcpy(&value, source + group * 2, 2);
                        value = static_cast<uint16_t>((value >> 8) | (value << 8));
                        cursor += std::snprintf(cursor, sizeof(text) - (cursor - text),
                                                group == 0 ? "%x" : ":%x", value);
                    }
                }
                const size_t needed = std::strlen(text) + 1;
                if (frame.generalPurpose[3] < needed) {
                    setDarwinErrno(state, kDarwinERANGE);
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                auto status = writeGuestValue(frame, frame.generalPurpose[2],
                                              text, needed, "inet_ntop");
                if (!status) return status;
                frame.generalPurpose[0] = frame.generalPurpose[2];
                return core::Status::ok();
            }
            if (symbol == "inet_pton") {
                std::string text;
                auto status = readGuestCString(frame, frame.generalPurpose[1], text,
                                               "inet_pton");
                if (!status) return status;
                const int family = static_cast<int>(frame.generalPurpose[0]);
                uint8_t bytes[16] = {};
                bool valid = false;
                if (family == 2) {
                    unsigned a = 0, b = 0, c = 0, d = 0;
                    char tail = 0;
                    if (std::sscanf(text.c_str(), "%u.%u.%u.%u%c", &a, &b, &c, &d, &tail) == 4 &&
                        a < 256 && b < 256 && c < 256 && d < 256) {
                        bytes[0] = static_cast<uint8_t>(a);
                        bytes[1] = static_cast<uint8_t>(b);
                        bytes[2] = static_cast<uint8_t>(c);
                        bytes[3] = static_cast<uint8_t>(d);
                        valid = true;
                    }
                } else if (family == 10) {
                    if (text == "::") {
                        valid = true;
                    } else if (text == "::1") {
                        bytes[15] = 1;
                        valid = true;
                    } else {
                        // Parse eight hexadecimal groups, with optional "::".
                        uint16_t groups[8] = {};
                        int groupCount = 0;
                        int gapIndex = -1;
                        size_t cursor = 0;
                        bool parseFailed = false;
                        while (cursor <= text.size()) {
                            const size_t colon = text.find(':', cursor);
                            const size_t end = colon == std::string::npos
                                ? text.size() : colon;
                            if (end == cursor) {
                                if (gapIndex >= 0) { parseFailed = true; break; }
                                gapIndex = groupCount;
                            } else {
                                if (groupCount >= 8) { parseFailed = true; break; }
                                const std::string part = text.substr(cursor, end - cursor);
                                char* parseEnd = nullptr;
                                const unsigned long value =
                                    std::strtoul(part.c_str(), &parseEnd, 16);
                                if (parseEnd == part.c_str() ||
                                    *parseEnd != '\0' || value > 0xFFFF) {
                                    parseFailed = true;
                                    break;
                                }
                                groups[groupCount++] = static_cast<uint16_t>(value);
                            }
                            if (colon == std::string::npos) break;
                            cursor = colon + 1;
                        }
                        if (!parseFailed && groupCount <= 8) {
                            uint16_t expanded[8] = {};
                            if (gapIndex >= 0) {
                                const int after = groupCount - gapIndex;
                                for (int i = 0; i < gapIndex; ++i) expanded[i] = groups[i];
                                for (int i = 0; i < after; ++i)
                                    expanded[7 - i] = groups[groupCount - 1 - i];
                            } else if (groupCount == 8) {
                                for (int i = 0; i < 8; ++i) expanded[i] = groups[i];
                            } else {
                                parseFailed = true;
                            }
                            if (!parseFailed) {
                                const bool embeddedV4 =
                                    text.find('.') != std::string::npos;
                                if (!embeddedV4) {
                                    for (int i = 0; i < 8; ++i) {
                                        bytes[i * 2] = static_cast<uint8_t>(expanded[i] >> 8);
                                        bytes[i * 2 + 1] = static_cast<uint8_t>(expanded[i]);
                                    }
                                    valid = true;
                                }
                            }
                        }
                    }
                }
                if (!valid) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                status = writeGuestValue(frame, frame.generalPurpose[2], bytes,
                                         family == 10 ? 16 : 4, "inet_pton");
                if (!status) return status;
                frame.generalPurpose[0] = 1;
                return core::Status::ok();
            }
            if (symbol == "gai_strerror") {
                uint64_t address = 0;
                auto status = state->returnArena.store("address resolution error", address);
                if (!status) return status;
                frame.generalPurpose[0] = address;
                return core::Status::ok();
            }
            if (symbol == "getifaddrs") {
                if (frame.generalPurpose[0] != 0) {
                    uint64_t zero = 0;
                    (void)writeGuestValue(frame, frame.generalPurpose[0], &zero,
                                          sizeof(zero), symbol);
                }
                setDarwinErrno(state, kDarwinENOSYS);
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol == "freeifaddrs") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "accept" || symbol == "bind" || symbol == "connect" ||
                symbol == "getsockname" || symbol == "getpeername" ||
                symbol == "listen" || symbol == "setsockopt" || symbol == "getsockopt" ||
                symbol == "sendto" || symbol == "recvfrom" || symbol == "sendmsg" ||
                symbol == "recvmsg" || symbol == "shutdown" || symbol == "socketpair") {
                setDarwinErrno(state, kDarwinENOSYS);
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol == "socket") {
                setDarwinErrno(state, kDarwinENOSYS);
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }

            // ---- atexit ------------------------------------------------------
            // ---- MallocStackLoggingDT / Misc closure libSystem additions -----
            if (symbol == "_simple_salloc" || symbol == "_simple_string") {
                const uint64_t buffer = providerGuestDataSlot(
                    state, "simple_log_buffer", 4096);
                if (buffer != 0) reinterpret_cast<char*>(buffer)[0] = '\0';
                frame.generalPurpose[0] = buffer;
                return core::Status::ok();
            }
            if (symbol == "_simple_sfree" || symbol == "_simple_put" ||
                symbol == "_simple_dprintf" || symbol == "_simple_vdprintf" ||
                symbol == "_simple_vsprintf" || symbol == "_simple_sprintf" ||
                symbol == "_simple_asl_log" || symbol == "_malloc_no_asl_log") {
                if (symbol == "_simple_sprintf" || symbol == "_simple_vsprintf") {
                    const uint64_t out = frame.generalPurpose[0];
                    if (out != 0) {
                        const uint64_t buffer = providerGuestDataSlot(
                            state, "simple_log_buffer", 4096);
                        if (buffer != 0) reinterpret_cast<char*>(buffer)[0] = '\0';
                        (void)writeGuestValue(frame, out, &buffer, sizeof(buffer),
                                              symbol);
                    }
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "abort_with_reason") {
                return fatalGuest("abort_with_reason called by guest");
            }
            if (symbol == "_Exit" || symbol == "exit") {
                return fatalGuest(symbol + "(" +
                                  std::to_string(static_cast<int64_t>(
                                      frame.generalPurpose[0])) + ")");
            }
            if (symbol == "random") {
                frame.generalPurpose[0] = static_cast<uint64_t>(std::rand());
                return core::Status::ok();
            }
            if (symbol == "srandom") {
                std::srand(static_cast<unsigned int>(frame.generalPurpose[0]));
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "fclonefileat") {
                setDarwinErrno(state, kDarwinENOSYS);
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol == "mach_vm_read") {
                frame.generalPurpose[0] = 5;
                return core::Status::ok();
            }
            if (symbol == "_os_assumes_log") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "getfsstat") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "getopt") {
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol.starts_with("stackshot_")) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "strsnvisx") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "uuid_compare" || symbol == "uuid_copy" ||
                symbol == "uuid_is_null" || symbol == "uuid_parse" ||
                symbol == "uuid_generate_random") {
                if (symbol == "uuid_compare") {
                    const auto* a = readableGuestBytes(frame, frame.generalPurpose[0], 16);
                    const auto* b = readableGuestBytes(frame, frame.generalPurpose[1], 16);
                    if (a == nullptr || b == nullptr) {
                        return core::Status::error(core::StatusCode::InvalidFormat,
                                                   "uuid_compare input is unreadable");
                    }
                    frame.generalPurpose[0] = static_cast<uint64_t>(
                        static_cast<int64_t>(std::memcmp(a, b, 16)));
                } else if (symbol == "uuid_is_null") {
                    const auto* a = readableGuestBytes(frame, frame.generalPurpose[0], 16);
                    if (a == nullptr) {
                        return core::Status::error(core::StatusCode::InvalidFormat,
                                                   "uuid_is_null input is unreadable");
                    }
                    bool allZero = true;
                    for (int i = 0; i < 16; ++i) if (a[i] != 0) { allZero = false; break; }
                    frame.generalPurpose[0] = allZero ? 1U : 0U;
                } else if (symbol == "uuid_copy") {
                    const auto* src = readableGuestBytes(frame, frame.generalPurpose[1], 16);
                    if (src == nullptr) {
                        return core::Status::error(core::StatusCode::InvalidFormat,
                                                   "uuid_copy source is unreadable");
                    }
                    uint8_t bytes[16];
                    std::memcpy(bytes, src, 16);
                    auto status = writeGuestValue(frame, frame.generalPurpose[0], bytes,
                                                  16, "uuid_copy");
                    if (!status) return status;
                    frame.generalPurpose[0] = frame.generalPurpose[0];
                } else if (symbol == "uuid_generate_random") {
                    uint8_t bytes[16] = {};
                    std::random_device device;
                    for (int i = 0; i < 16; ++i) bytes[i] = static_cast<uint8_t>(device());
                    bytes[6] = static_cast<uint8_t>((bytes[6] & 0x0F) | 0x40);
                    bytes[8] = static_cast<uint8_t>((bytes[8] & 0x3F) | 0x80);
                    auto status = writeGuestValue(frame, frame.generalPurpose[0], bytes,
                                                  16, "uuid_generate_random");
                    if (!status) return status;
                    frame.generalPurpose[0] = 0;
                } else {
                    std::string text;
                    auto status = readGuestCString(frame, frame.generalPurpose[0], text,
                                                   "uuid_parse");
                    if (!status) return status;
                    uint8_t bytes[16] = {};
                    bool valid = text.size() == 36;
                    for (int i = 0; valid && i < 16; ++i) {
                        const size_t pos = static_cast<size_t>(i < 4 ? i * 2 :
                            i < 6 ? i * 2 + 1 : i < 8 ? i * 2 + 2 : i < 10 ? i * 2 + 3 :
                            i * 2 + 4);
                        auto hex = [](char c) -> int {
                            if (c >= '0' && c <= '9') return c - '0';
                            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                            return -1;
                        };
                        const int hi = hex(text[pos]);
                        const int lo = hex(text[pos + 1]);
                        if (hi < 0 || lo < 0) { valid = false; break; }
                        bytes[i] = static_cast<uint8_t>((hi << 4) | lo);
                    }
                    if (valid) {
                        status = writeGuestValue(frame, frame.generalPurpose[1], bytes,
                                                 16, "uuid_parse");
                        if (!status) return status;
                        frame.generalPurpose[0] = 0;
                    } else {
                        frame.generalPurpose[0] = ~uint64_t{0};
                    }
                }
                return core::Status::ok();
            }
            if (symbol == "valloc" || symbol == "malloc_type_valloc") {
                frame.generalPurpose[0] = state->primitives.allocateGuestMemory(
                    static_cast<size_t>(frame.generalPurpose[0]), 16384);
                return core::Status::ok();
            }
            if (symbol == "dyld_get_prog_image_header" ||
                symbol == "_dyld_get_prog_image_header") {
                uint64_t header = state->machHeaderAddress;
                if (header == 0) {
                    Win32GuestDynamicLoader loader;
                    const auto status = state->dynamicLinker.snapshot(loader);
                    if (!status) return status;
                    if (loader.imageCount && loader.imageHeader && loader.imageCount() > 0) {
                        header = loader.imageHeader(0);
                    }
                }
                frame.generalPurpose[0] = header;
                return core::Status::ok();
            }
            if (symbol == "dyld_get_program_sdk_version") {
                // dyld encodes SDK versions as major<<16 | minor<<8 | patch.
                frame.generalPurpose[0] = (27U << 16) | (3U << 8);
                return core::Status::ok();
            }
            if (symbol == "dyld_program_minos_at_least") {
                const uint64_t requested = frame.generalPurpose[0];
                frame.generalPurpose[0] =
                    requested <= ((27U << 16) | (3U << 8)) ? 1U : 0U;
                return core::Status::ok();
            }
            if (symbol == "memset_pattern8") {
                const uint64_t destination = frame.generalPurpose[0];
                const uint64_t pattern = frame.generalPurpose[1];
                const size_t count = static_cast<size_t>(frame.generalPurpose[2]);
                if (count == 0) { frame.generalPurpose[0] = 0; return core::Status::ok(); }
                const auto* patternBytes = readableGuestBytes(frame, pattern, 8);
                if (patternBytes == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "memset_pattern8 pattern is unreadable");
                }
                uint8_t copy[8];
                std::memcpy(copy, patternBytes, sizeof(copy));
                auto* out = writableGuestBytes(frame, destination, count);
                if (out == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "memset_pattern8 destination is unwritable");
                }
                for (size_t offset = 0; offset < count; offset += 8) {
                    std::memcpy(out + offset, copy,
                                (std::min)(size_t{8}, count - offset));
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "poll") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "select") {
                for (size_t index = 1; index <= 3; ++index) {
                    if (frame.generalPurpose[index] != 0) {
                        std::vector<uint8_t> zeros(128, 0);
                        // Zero only the readable/writable portion we can validate.
                        auto* bytes = writableGuestBytes(frame, frame.generalPurpose[index], 16);
                        if (bytes != nullptr) std::memcpy(bytes, zeros.data(), 16);
                    }
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "send" || symbol == "recv") {
                setDarwinErrno(state, kDarwinENOSYS);
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol == "rand_r") {
                uint32_t seed = 1;
                auto* slot = writableGuestBytes(frame, frame.generalPurpose[0], 4);
                if (slot == nullptr) return invalidGuestMemory("rand_r");
                std::memcpy(&seed, slot, 4);
                seed = seed * 1103515245U + 12345U;
                std::memcpy(slot, &seed, 4);
                frame.generalPurpose[0] = (seed >> 16) & 0x7FFF;
                return core::Status::ok();
            }
            if (symbol == "gethostbyname") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "mach_port_destruct" || symbol == "mach_port_get_attributes" ||
                symbol == "mach_port_guard" || symbol == "mach_port_set_mscount" ||
                symbol == "mach_port_unguard") {
                frame.generalPurpose[0] = 5;
                return core::Status::ok();
            }
            if (symbol == "__strcat_chk" || symbol == "__strncat_chk" ||
                symbol == "__strlcat_chk") {
                const uint64_t destination = frame.generalPurpose[0];
                std::string source;
                auto status = readGuestCString(frame, frame.generalPurpose[1], source,
                                               symbol);
                if (!status) return status;
                const size_t capacity = symbol == "__strlcat_chk"
                    ? static_cast<size_t>(frame.generalPurpose[2])
                    : static_cast<size_t>(frame.generalPurpose[3]);
                const size_t limit = symbol == "__strncat_chk"
                    ? static_cast<size_t>(frame.generalPurpose[2]) : capacity;
                if (capacity == 0) {
                    frame.generalPurpose[0] = destination;
                    return core::Status::ok();
                }
                auto* bytes = writableGuestBytes(frame, destination, capacity);
                if (bytes == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               symbol + " destination is unwritable");
                }
                const void* nul = std::memchr(bytes, 0, capacity);
                const size_t current = nul == nullptr
                    ? capacity : static_cast<size_t>(
                          static_cast<const uint8_t*>(nul) - bytes);
                if (current == capacity) {
                    frame.generalPurpose[0] = symbol == "__strlcat_chk"
                        ? current + source.size() : destination;
                    return core::Status::ok();
                }
                size_t available = capacity - current - 1;
                if (symbol == "__strncat_chk") available = (std::min)(available, limit);
                const size_t copy = (std::min)(available, source.size());
                if (copy != 0) std::memcpy(bytes + current, source.data(), copy);
                bytes[current + copy] = 0;
                frame.generalPurpose[0] = symbol == "__strlcat_chk"
                    ? current + source.size() : destination;
                return core::Status::ok();
            }
            if (symbol == "__snprintf_chk") {
                const uint64_t destination = frame.generalPurpose[0];
                const size_t size = static_cast<size_t>(frame.generalPurpose[1]);
                if (destination != 0 && size > 0) {
                    auto* out = writableGuestBytes(frame, destination, 1);
                    if (out != nullptr) out[0] = 0;
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "__darwin_check_fd_set_overflow") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "os_eligibility_get_domain_answer") {
                if (frame.generalPurpose[1] != 0 && frame.generalPurpose[2] != 0) {
                    const size_t requested = static_cast<size_t>(frame.generalPurpose[2]);
                    auto* out = writableGuestBytes(frame, frame.generalPurpose[1],
                                                   (std::min)(requested, size_t{64}));
                    if (out != nullptr) std::memset(out, 0, (std::min)(requested, size_t{64}));
                }
                if (frame.generalPurpose[3] != 0 && frame.generalPurpose[4] != 0) {
                    const size_t requested = static_cast<size_t>(frame.generalPurpose[4]);
                    auto* out = writableGuestBytes(frame, frame.generalPurpose[3],
                                                   (std::min)(requested, size_t{64}));
                    if (out != nullptr) std::memset(out, 0, (std::min)(requested, size_t{64}));
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "isalnum" || symbol == "isdigit" || symbol == "isprint" ||
                symbol == "isspace" || symbol == "isupper" || symbol == "tolower") {
                const int ch = static_cast<int>(static_cast<int32_t>(frame.generalPurpose[0]));
                int result = 0;
                if (symbol == "isalnum") result = std::isalnum(ch) != 0;
                else if (symbol == "isdigit") result = std::isdigit(ch) != 0;
                else if (symbol == "isprint") result = std::isprint(ch) != 0;
                else if (symbol == "isspace") result = std::isspace(ch) != 0;
                else if (symbol == "isupper") result = std::isupper(ch) != 0;
                else result = std::tolower(ch);
                frame.generalPurpose[0] = static_cast<uint64_t>(
                    static_cast<int64_t>(result));
                return core::Status::ok();
            }
            if (symbol == "strspn") {
                std::string text, accept;
                auto status = readGuestCString(frame, frame.generalPurpose[0], text,
                                               "strspn");
                if (!status) return status;
                status = readGuestCString(frame, frame.generalPurpose[1], accept,
                                          "strspn accept");
                if (!status) return status;
                frame.generalPurpose[0] = text.find_first_not_of(accept) == std::string::npos
                    ? text.size() : text.find_first_not_of(accept);
                return core::Status::ok();
            }
            if (symbol == "strtoimax") {
                std::string text;
                auto status = readGuestCString(frame, frame.generalPurpose[0], text,
                                               "strtoimax");
                if (!status) return status;
                const int base = static_cast<int>(frame.generalPurpose[2]);
                char* end = nullptr;
                const long long value = std::strtoll(text.c_str(), &end, base);
                if (frame.generalPurpose[1] != 0) {
                    uint64_t endAddress = frame.generalPurpose[0] +
                        static_cast<uint64_t>(end - text.c_str());
                    auto endStatus = writeGuestValue(frame, frame.generalPurpose[1],
                                                     &endAddress, sizeof(endAddress),
                                                     "strtoimax endptr");
                    if (!endStatus) return endStatus;
                }
                frame.generalPurpose[0] = static_cast<uint64_t>(static_cast<int64_t>(value));
                return core::Status::ok();
            }
            if (symbol == "wcschr") {
                const uint32_t wanted = static_cast<uint32_t>(frame.generalPurpose[1]);
                uint64_t address = frame.generalPurpose[0];
                for (size_t index = 0; index < (1U << 20); ++index) {
                    const auto* unit = readableGuestBytes(frame, address + index * 4, 4);
                    if (unit == nullptr) {
                        return core::Status::error(core::StatusCode::InvalidFormat,
                                                   "wcschr input is unreadable");
                    }
                    uint32_t value = 0;
                    std::memcpy(&value, unit, 4);
                    if (value == wanted) {
                        frame.generalPurpose[0] = address + index * 4;
                        return core::Status::ok();
                    }
                    if (value == 0) break;
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "wcscpy") {
                const uint64_t destination = frame.generalPurpose[0];
                const uint64_t source = frame.generalPurpose[1];
                size_t index = 0;
                for (; index < (1U << 20); ++index) {
                    const auto* unit = readableGuestBytes(frame, source + index * 4, 4);
                    if (unit == nullptr) {
                        return core::Status::error(core::StatusCode::InvalidFormat,
                                                   "wcscpy source is unreadable");
                    }
                    uint32_t value = 0;
                    std::memcpy(&value, unit, 4);
                    auto status = writeGuestValue(frame, destination + index * 4,
                                                  &value, 4, "wcscpy");
                    if (!status) return status;
                    if (value == 0) break;
                }
                frame.generalPurpose[0] = destination;
                return core::Status::ok();
            }
            if (symbol == "wmemmove") {
                const uint64_t destination = frame.generalPurpose[0];
                const uint64_t source = frame.generalPurpose[1];
                const size_t count = static_cast<size_t>(frame.generalPurpose[2]);
                const size_t bytes = count * 4;
                std::vector<uint8_t> data;
                auto status = copyGuestBytes(frame, source, bytes, data, "wmemmove source");
                if (!status) return status;
                status = writeGuestValue(frame, destination, data.data(), bytes, "wmemmove");
                if (!status) return status;
                frame.generalPurpose[0] = destination;
                return core::Status::ok();
            }
            if (symbol == "ctime_r") {
                const auto* timeBytes = readableGuestBytes(frame, frame.generalPurpose[0],
                                                           sizeof(int64_t));
                if (timeBytes == nullptr) { frame.generalPurpose[0] = 0; return core::Status::ok(); }
                int64_t seconds = 0;
                std::memcpy(&seconds, timeBytes, sizeof(seconds));
                std::time_t hostTime = static_cast<std::time_t>(seconds);
                char buffer[64] = {};
                if (ctime_s(buffer, sizeof(buffer), &hostTime) != 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                char* newline = std::strchr(buffer, '\n');
                if (newline != nullptr) newline[1] = '\0';
                auto status = writeGuestValue(frame, frame.generalPurpose[1], buffer,
                                              std::strlen(buffer) + 1, "ctime_r");
                if (!status) return status;
                frame.generalPurpose[0] = frame.generalPurpose[1];
                return core::Status::ok();
            }
            if (symbol == "mktime" || symbol == "timegm") {
                const uint64_t tmAddress = frame.generalPurpose[0];
                const auto* raw = readableGuestBytes(frame, tmAddress, 36);
                if (raw == nullptr) {
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                int32_t fields[9] = {};
                std::memcpy(fields, raw, sizeof(fields));
                struct tm host{};
                host.tm_sec = fields[0]; host.tm_min = fields[1]; host.tm_hour = fields[2];
                host.tm_mday = fields[3]; host.tm_mon = fields[4]; host.tm_year = fields[5];
                host.tm_wday = fields[6]; host.tm_yday = fields[7]; host.tm_isdst = fields[8];
                const __time64_t value = symbol == "timegm"
                    ? _mkgmtime64(&host) : _mktime64(&host);
                frame.generalPurpose[0] = value == -1 ? ~uint64_t{0}
                    : static_cast<uint64_t>(static_cast<int64_t>(value));
                if (value != -1) {
                    uint8_t updated[56] = {};
                    const int32_t outFields[9] = {host.tm_sec, host.tm_min, host.tm_hour,
                        host.tm_mday, host.tm_mon, host.tm_year, host.tm_wday,
                        host.tm_yday, host.tm_isdst};
                    std::memcpy(updated, outFields, sizeof(outFields));
                    (void)writeGuestValue(frame, tmAddress, updated, 36, symbol);
                }
                return core::Status::ok();
            }
            if (symbol == "clonefile" || symbol == "fgetattrlist" ||
                symbol == "fsetattrlist" || symbol == "setattrlist") {
                if (symbol == "clonefile") {
                    setDarwinErrno(state, kDarwinENOSYS);
                } else {
                    setDarwinErrno(state, kDarwinENOTSUP);
                }
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol == "mbr_sid_to_string" || symbol == "mbr_sid_to_uuid" ||
                symbol == "mbr_string_to_sid" || symbol == "mbr_uuid_to_sid") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "realpath" || symbol == "realpath$DARWIN_EXTSN") {
                std::string path;
                auto status = readGuestCString(frame, frame.generalPurpose[0], path,
                                               "realpath path");
                if (!status) return status;
                char resolved[_MAX_PATH] = {};
                if (_fullpath(resolved, path.c_str(), sizeof(resolved)) == nullptr) {
                    setDarwinErrno(state, kDarwinENOENT);
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                std::string canonical = darwinAbsolutePathFromHost(resolved);
                const uint64_t output = frame.generalPurpose[1];
                if (output != 0) {
                    auto writeStatus = writeGuestValue(frame, output, canonical.c_str(),
                                                       canonical.size() + 1, "realpath out");
                    if (!writeStatus) return writeStatus;
                    frame.generalPurpose[0] = output;
                } else {
                    uint64_t address = 0;
                    auto storeStatus = state->returnArena.store(canonical, address);
                    if (!storeStatus) return storeStatus;
                    frame.generalPurpose[0] = address;
                }
                return core::Status::ok();
            }
            if (symbol == "mbr_gid_to_uuid" || symbol == "mbr_uid_to_uuid" ||
                symbol == "mbr_uuid_to_id") {
                if (symbol == "mbr_uuid_to_id") {
                    if (frame.generalPurpose[2] != 0) {
                        const int32_t id = 0;
                        auto status = writeGuestValue(frame, frame.generalPurpose[2], &id,
                                                      4, symbol);
                        if (!status) return status;
                    }
                    if (frame.generalPurpose[3] != 0) {
                        const int32_t type = 0;
                        auto status = writeGuestValue(frame, frame.generalPurpose[3], &type,
                                                      4, symbol);
                        if (!status) return status;
                    }
                } else if (frame.generalPurpose[1] != 0) {
                    uint8_t uuidBytes[16] = {};
                    const uint32_t id = static_cast<uint32_t>(frame.generalPurpose[0]);
                    std::memcpy(uuidBytes, &id, sizeof(id));
                    auto status = writeGuestValue(frame, frame.generalPurpose[1],
                                                  uuidBytes, 16, symbol);
                    if (!status) return status;
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "fchdir" || symbol == "fchflags" || symbol == "lchflags" ||
                symbol == "lchown" || symbol == "flistxattr" || symbol == "fremovexattr" ||
                symbol == "lutimes") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "fpathconf" || symbol == "pathconf") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "mkdirat") {
                const int dirFd = static_cast<int>(frame.generalPurpose[0]);
                std::string path;
                auto status = readGuestCString(frame, frame.generalPurpose[1], path,
                                               "mkdirat");
                if (!status) return status;
                bool ok = false;
                path = resolveAtPath(frame, dirFd, path, ok);
                if (!ok) { setDarwinErrno(state, kDarwinEBADF); frame.generalPurpose[0] = ~uint64_t{0}; return core::Status::ok(); }
                frame.generalPurpose[0] = _mkdir(path.c_str()) == 0 ? 0 : ~uint64_t{0};
                if (frame.generalPurpose[0] == ~uint64_t{0})
                    setDarwinErrno(state, darwinErrnoFromHost(errno));
                return core::Status::ok();
            }
            if (symbol == "linkat" || symbol == "symlinkat" || symbol == "readlinkat" ||
                symbol == "mkfifoat" || symbol == "mknodat") {
                setDarwinErrno(state, kDarwinENOSYS);
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }
            if (symbol == "CCCryptorCreateWithMode" || symbol == "CCCryptorRelease" ||
                symbol == "CCCryptorReset" || symbol == "CCCryptorUpdate" ||
                symbol == "CCKeyDerivationPBKDF") {
                frame.generalPurpose[0] = static_cast<uint64_t>(
                    static_cast<int64_t>(-4305));  // kCCUnimplemented
                return core::Status::ok();
            }
            if (symbol == "CCHmacInit" || symbol == "CCHmacUpdate" ||
                symbol == "CCHmacFinal") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol.starts_with("acl_")) {
                if (symbol == "acl_get_file" || symbol == "acl_get_fd" ||
                    symbol == "acl_get_fd_np" || symbol == "acl_get_link_np" ||
                    symbol == "acl_dup" || symbol == "acl_init" ||
                    symbol == "acl_get_qualifier") {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                if (symbol == "acl_free") {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }

            if (symbol == "atexit" || symbol == "atexit_b") {
                const uint64_t function = frame.generalPurpose[0];
                uint64_t callback = function;
                uint64_t argument = 0;
                if (symbol == "atexit_b") {
                    const auto* block = readableGuestBytes(frame, function + 16, 8);
                    if (block == nullptr) {
                        return core::Status::error(core::StatusCode::InvalidFormat,
                                                   "atexit_b block is unreadable");
                    }
                    std::memcpy(&callback, block, sizeof(callback));
                    argument = function;
                }
                Win32GuestDynamicLoader loader;
                auto status = state->dynamicLinker.snapshot(loader);
                if (!status) return status;
                if (loader.atExit && callback != 0) {
                    status = loader.atExit(callback, argument, 0);
                    if (!status) return status;
                }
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
    // Own the normalized name: provider callbacks are invoked long after the
    // symbol table's temporary string_view has gone away.
    const std::string symbol(bareSymbol(symbolName));
    if (!state->primitivesStatus) return state->primitivesStatus;
    {
        bool primitiveHandled = false;
        auto primitiveStatus = state->primitives.bind(
            symbolName, bridge, guestAddress, primitiveHandled);
        if (!primitiveStatus) return primitiveStatus;
        if (primitiveHandled) return core::Status::ok();
    }
    if (symbol == "qos_class_main") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                // Darwin's main thread runs at the default QoS class; matches
                // the value published by qos_class_self().
                frame.generalPurpose[0] = 0x15;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "pthread_is_threaded_np") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                // Mosaic always owns at least the watchdog/worker threads.
                frame.generalPurpose[0] = 1;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "pthread_atfork") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                // fork() is unavailable on Win32, so the handlers registered by
                // pthread_atfork are never invoked. Registration succeeds per
                // POSIX while the actual fork calls fail closed.
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "pthread_setschedparam") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                // Scheduling priority is advisory on the Win32 host.
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "pthread_kill") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                const int signal = static_cast<int>(frame.generalPurpose[1]);
                // Signal 0 is a pure existence probe; real signal delivery is
                // not implemented, so report ENOSYS instead of pretending to
                // have delivered it.
                frame.generalPurpose[0] =
                    signal == 0 ? 0U : static_cast<uint64_t>(78U);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "kdebug_is_enabled") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "os_retain") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                // os_retain returns its argument unchanged; opaque os_* tokens
                // live for the process lifetime in this runtime.
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "sys_dcache_flush") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                // x86-64 has coherent instruction/data caches; no flush needed.
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "getiopolicy_np" || symbol == "setiopolicy_np") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                // IOPOL_DEFAULT == 0; setting a per-process I/O policy is
                // advisory and unsupported by the Win32 host.
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "NSVersionOfLinkTimeLibrary" ||
        symbol == "NSVersionOfRunTimeLibrary") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                // No Darwin library version table is present; 0 is the
                // documented "library not found" result.
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "bcmp") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                const size_t length = static_cast<size_t>(frame.generalPurpose[2]);
                if (length == 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const auto* left = readableGuestBytes(
                    frame, frame.generalPurpose[0], length);
                const auto* right = readableGuestBytes(
                    frame, frame.generalPurpose[1], length);
                if (left == nullptr || right == nullptr) {
                    return core::Status::error(
                        core::StatusCode::InvalidFormat,
                        "bcmp touches unmapped guest memory");
                }
                frame.generalPurpose[0] = static_cast<uint64_t>(
                    static_cast<int64_t>(std::memcmp(left, right, length)));
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "index") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                const uint64_t address = frame.generalPurpose[0];
                std::string text;
                auto status = readGuestCString(frame, address, text, "index string");
                if (!status) return status;
                const int target = static_cast<int>(frame.generalPurpose[1]);
                if (target == 0) {
                    frame.generalPurpose[0] =
                        address + static_cast<uint64_t>(text.size());
                    return core::Status::ok();
                }
                if (target < 0 || target > 0xff) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const auto found = text.find(static_cast<char>(target));
                frame.generalPurpose[0] = found == std::string::npos
                    ? 0 : address + static_cast<uint64_t>(found);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "isxdigit") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                const int ch = static_cast<int>(frame.generalPurpose[0]);
                const bool digit = (ch >= '0' && ch <= '9') ||
                                   (ch >= 'a' && ch <= 'f') ||
                                   (ch >= 'A' && ch <= 'F');
                frame.generalPurpose[0] = digit ? 1U : 0U;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "stpcpy" || symbol == "__stpcpy_chk") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [symbol](auto& frame) -> core::Status {
                const uint64_t destination = frame.generalPurpose[0];
                std::string text;
                auto status = readGuestCString(
                    frame, frame.generalPurpose[1], text, "stpcpy source");
                if (!status) return status;
                if (symbol == "__stpcpy_chk" &&
                    frame.generalPurpose[2] < text.size() + 1U) {
                    return core::Status::error(
                        core::StatusCode::IntegrityFailure,
                        "__stpcpy_chk detected a guest buffer overflow");
                }
                auto* out = writableGuestBytes(frame, destination,
                                               text.size() + 1U);
                if (out == nullptr) {
                    return core::Status::error(
                        core::StatusCode::InvalidFormat,
                        "stpcpy destination is not writable");
                }
                std::memcpy(out, text.data(), text.size() + 1U);
                frame.generalPurpose[0] =
                    destination + static_cast<uint64_t>(text.size());
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "stpncpy") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                const uint64_t destination = frame.generalPurpose[0];
                const uint64_t source = frame.generalPurpose[1];
                const size_t count = static_cast<size_t>(frame.generalPurpose[2]);
                if (count == 0) {
                    frame.generalPurpose[0] = destination;
                    return core::Status::ok();
                }
                // stpncpy pads with NUL bytes through the full count when the
                // source is shorter and returns dst+count when no NUL exists
                // in the first count source bytes.
                auto* out = writableGuestBytes(frame, destination, count);
                if (out == nullptr) {
                    return core::Status::error(
                        core::StatusCode::InvalidFormat,
                        "stpncpy destination is not writable");
                }
                size_t copied = 0;
                bool terminated = false;
                while (copied < count) {
                    const auto* sourceByte = readableGuestBytes(
                        frame, source + copied, 1);
                    if (sourceByte == nullptr) {
                        return core::Status::error(
                            core::StatusCode::InvalidFormat,
                            "stpncpy source is outside readable guest memory");
                    }
                    if (*sourceByte == 0) {
                        terminated = true;
                        break;
                    }
                    out[copied++] = *sourceByte;
                }
                if (terminated) {
                    std::memset(out + copied, 0, count - copied);
                    frame.generalPurpose[0] =
                        destination + static_cast<uint64_t>(copied);
                } else {
                    frame.generalPurpose[0] = destination + count;
                }
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "difftime") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                const double result =
                    static_cast<double>(static_cast<int64_t>(frame.generalPurpose[0])) -
                    static_cast<double>(static_cast<int64_t>(frame.generalPurpose[1]));
                std::memcpy(frame.vectors[0].data(), &result, sizeof(result));
                frame.vectors[0][1] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "strtol_l" || symbol == "strtoul_l" ||
        symbol == "strtoimax_l") {
        return bindStrtol(symbolName, bridge, state, guestAddress);
    }
    if (symbol == "malloc_type_zone_calloc") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [state](auto& frame) {
                // Signature: (zone, num_items, size, type_id). Zone and type
                // are bookkeeping only for the single guest heap.
                const uint64_t count = frame.generalPurpose[1];
                const uint64_t size = frame.generalPurpose[2];
                if (size != 0 &&
                    count > std::numeric_limits<size_t>::max() / size) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const size_t bytes = static_cast<size_t>(count * size);
                const uint64_t address = state->primitives.allocateGuestMemory(
                    bytes == 0 ? 1 : bytes);
                if (address != 0 && bytes != 0) {
                    std::memset(reinterpret_cast<void*>(address), 0, bytes);
                }
                frame.generalPurpose[0] = address;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "malloc_type_zone_memalign" ||
        symbol == "malloc_zone_memalign") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [state, symbol](auto& frame) {
                const size_t alignment =
                    static_cast<size_t>(frame.generalPurpose[1]);
                const size_t size = static_cast<size_t>(frame.generalPurpose[2]);
                if (alignment == 0 || (alignment & (alignment - 1U)) != 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                (void)symbol;
                frame.generalPurpose[0] =
                    state->primitives.allocateGuestMemory(
                        size == 0 ? 1 : size, alignment);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "malloc_type_posix_memalign") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [state](auto& frame) {
                // Signature: (void **memptr, size_t alignment, size_t size,
                // malloc_type_id_t type_id); returns an errno value.
                const uint64_t output = frame.generalPurpose[0];
                const size_t alignment =
                    static_cast<size_t>(frame.generalPurpose[1]);
                const size_t size = static_cast<size_t>(frame.generalPurpose[2]);
                if (output == 0 || alignment == 0 ||
                    (alignment & (alignment - 1U)) != 0 ||
                    alignment % sizeof(void*) != 0) {
                    frame.generalPurpose[0] = 22;  // EINVAL
                    return core::Status::ok();
                }
                auto* slot = writableGuestBytes(frame, output, sizeof(uint64_t));
                if (slot == nullptr) {
                    return core::Status::error(
                        core::StatusCode::InvalidFormat,
                        "malloc_type_posix_memalign out-parameter is unmapped");
                }
                const uint64_t memory = state->primitives.allocateGuestMemory(
                    size == 0 ? 1 : size, alignment);
                if (memory == 0) {
                    frame.generalPurpose[0] = 12;  // ENOMEM
                    return core::Status::ok();
                }
                std::memcpy(slot, &memory, sizeof(memory));
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "malloc_zone_batch_malloc") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [state](auto& frame) {
                // Signature: (zone, size, void **results, unsigned count).
                const size_t size = static_cast<size_t>(frame.generalPurpose[1]);
                const uint64_t results = frame.generalPurpose[2];
                const uint64_t count = frame.generalPurpose[3];
                if (count == 0 || count > (1U << 20)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                auto* slots = writableGuestBytes(
                    frame, results, static_cast<size_t>(count) * sizeof(uint64_t));
                if (slots == nullptr) {
                    return core::Status::error(
                        core::StatusCode::InvalidFormat,
                        "malloc_zone_batch_malloc results are unmapped");
                }
                uint64_t allocated = 0;
                for (uint64_t index = 0; index < count; ++index) {
                    const uint64_t memory = state->primitives.allocateGuestMemory(
                        size == 0 ? 1 : size);
                    if (memory == 0) break;
                    std::memcpy(slots + index * sizeof(uint64_t), &memory,
                                sizeof(memory));
                    ++allocated;
                }
                frame.generalPurpose[0] = allocated;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "malloc_zone_batch_free") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [state](auto& frame) {
                // Signature: (zone, void **to_be_freed, unsigned count).
                const uint64_t pointers = frame.generalPurpose[1];
                const uint64_t count = frame.generalPurpose[2];
                if (count == 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                if (count > (1U << 20)) {
                    return core::Status::error(
                        core::StatusCode::InvalidArgument,
                        "malloc_zone_batch_free count exceeds the safety limit");
                }
                const auto* slots = readableGuestBytes(
                    frame, pointers, static_cast<size_t>(count) * sizeof(uint64_t));
                if (slots == nullptr) {
                    return core::Status::error(
                        core::StatusCode::InvalidFormat,
                        "malloc_zone_batch_free pointers are unmapped");
                }
                for (uint64_t index = 0; index < count; ++index) {
                    uint64_t pointer = 0;
                    std::memcpy(&pointer, slots + index * sizeof(uint64_t),
                                sizeof(pointer));
                    if (pointer != 0) {
                        (void)state->primitives.releaseGuestMemory(pointer);
                    }
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "malloc_default_purgeable_zone") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [state](auto& frame) {
                frame.generalPurpose[0] = reinterpret_cast<uint64_t>(
                    &state->mallocDefaultZone);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "dyld_get_active_platform") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                // PLATFORM_MACOS from <mach-o/loader.h>.
                frame.generalPurpose[0] = 1;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "dyld_image_path_containing_address" ||
        symbol == "_dyld_image_path_containing_address" ||
        symbol == "_dyld_get_image_header_containing_address" ||
        symbol == "_dyld_get_image_vmaddr_slide" ||
        symbol == "_dyld_is_memory_immutable" ||
        symbol == "_dyld_shared_cache_contains_path" ||
        symbol == "dyld_has_inserted_or_interposing_libraries" ||
        symbol == "_dyld_has_inserted_or_interposing_libraries" ||
        symbol == "dyld_shared_cache_some_image_overridden" ||
        symbol == "_dyld_shared_cache_some_image_overridden") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [state, symbol](auto& frame) -> core::Status {
                if (symbol == "_dyld_is_memory_immutable") {
                    // Extracted shared-cache images are materialized in
                    // process-private, relocated memory, not in an immutable
                    // shared cache mapping.
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                if (symbol == "dyld_has_inserted_or_interposing_libraries" ||
                    symbol == "_dyld_has_inserted_or_interposing_libraries" ||
                    symbol == "dyld_shared_cache_some_image_overridden" ||
                    symbol == "_dyld_shared_cache_some_image_overridden" ||
                    symbol == "_dyld_shared_cache_contains_path") {
                    // No dyld shared cache or interposing libraries exist on
                    // Win32.
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                Win32GuestDynamicLoader loader;
                auto status = state->dynamicLinker.snapshot(loader);
                if (!status) return status;
                if (symbol == "_dyld_get_image_vmaddr_slide") {
                    const size_t index = static_cast<size_t>(frame.generalPurpose[0]);
                    frame.generalPurpose[0] =
                        loader.imageSlide ? loader.imageSlide(index) : 0;
                    return core::Status::ok();
                }
                Win32GuestAddressInfo info;
                if (!loader.addressInfo ||
                    !loader.addressInfo(frame.generalPurpose[0], info)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                if (symbol == "_dyld_get_image_header_containing_address") {
                    frame.generalPurpose[0] = info.imageBase;
                    return core::Status::ok();
                }
                if (info.imagePath.empty()) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                uint64_t address = 0;
                status = state->returnArena.store(
                    darwinAbsolutePathFromHost(info.imagePath), address);
                if (!status) return status;
                frame.generalPurpose[0] = address;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "_dyld_get_image_uuid") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                const uint64_t headerAddress = frame.generalPurpose[0];
                const uint64_t uuidAddress = frame.generalPurpose[1];
                if (headerAddress == 0 || uuidAddress == 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const auto* header = readableGuestBytes(frame, headerAddress, 32);
                if (header == nullptr) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                uint32_t magic = 0;
                uint32_t commandCount = 0;
                uint32_t commandsSize = 0;
                std::memcpy(&magic, header, 4);
                std::memcpy(&commandCount, header + 16, 4);
                std::memcpy(&commandsSize, header + 20, 4);
                if (magic != 0xfeedfacfU || commandsSize > (1U << 20)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const auto* commands = readableGuestBytes(
                    frame, headerAddress + 32, commandsSize);
                if (commands == nullptr) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                size_t offset = 0;
                for (uint32_t index = 0; index < commandCount; ++index) {
                    if (offset + 8 > commandsSize) break;
                    uint32_t cmd = 0;
                    uint32_t cmdSize = 0;
                    std::memcpy(&cmd, commands + offset, 4);
                    std::memcpy(&cmdSize, commands + offset + 4, 4);
                    if (cmdSize < 8 || offset + cmdSize > commandsSize) break;
                    if (cmd == 0x1bU && cmdSize >= 24) {  // LC_UUID
                        auto* uuid = writableGuestBytes(
                            frame, uuidAddress, 16);
                        if (uuid == nullptr) {
                            return core::Status::error(
                                core::StatusCode::InvalidFormat,
                                "_dyld_get_image_uuid output is unmapped");
                        }
                        std::memcpy(uuid, commands + offset + 8, 16);
                        frame.generalPurpose[0] = 1;
                        return core::Status::ok();
                    }
                    offset += cmdSize;
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "NXFindBestFatArch") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                const int32_t requestedType =
                    static_cast<int32_t>(frame.generalPurpose[0]);
                const uint64_t architectures = frame.generalPurpose[2];
                const uint32_t count =
                    static_cast<uint32_t>(frame.generalPurpose[3]);
                if (architectures == 0 || count == 0 || count > 64) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                // struct fat_arch is five 32-bit fields: cputype, cpusubtype,
                // offset, size, align.
                const auto* bytes = readableGuestBytes(
                    frame, architectures, static_cast<size_t>(count) * 20U);
                if (bytes == nullptr) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                for (uint32_t index = 0; index < count; ++index) {
                    int32_t type = 0;
                    std::memcpy(&type, bytes + index * 20U, sizeof(type));
                    if (type == requestedType || requestedType == -1) {
                        frame.generalPurpose[0] =
                            architectures + static_cast<uint64_t>(index) * 20U;
                        return core::Status::ok();
                    }
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "fegetround" || symbol == "fesetround") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                // FE_TONEAREST == 0 on Darwin; rounding-mode changes are
                // accepted as a no-op on the x86-64 host FPU.
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "getpwent") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                // No passwd database enumeration exists on Win32.
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "setpwent" || symbol == "endpwent") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "getgrnam" || symbol == "getgrgid") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "freehostent") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "getipnodebyname") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                // getaddrinfo/getipnodebyname are fail-closed on Win32.
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "inet_addr") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [state](auto& frame) {
                std::string text;
                auto status = readGuestCString(frame, frame.generalPurpose[0],
                                               text, "inet_addr input");
                if (!status) return status;
                unsigned int octets[4] = {0, 0, 0, 0};
                size_t cursor = 0;
                bool valid = true;
                for (int part = 0; part < 4; ++part) {
                    if (cursor >= text.size() || !std::isdigit(
                            static_cast<unsigned char>(text[cursor]))) {
                        valid = false;
                        break;
                    }
                    unsigned int value = 0;
                    int digits = 0;
                    while (cursor < text.size() && digits < 3 &&
                           std::isdigit(static_cast<unsigned char>(text[cursor]))) {
                        value = value * 10U +
                            static_cast<unsigned int>(text[cursor] - '0');
                        ++cursor;
                        ++digits;
                    }
                    if (value > 255U) { valid = false; break; }
                    octets[part] = value;
                    if (part < 3) {
                        if (cursor >= text.size() || text[cursor] != '.') {
                            valid = false;
                            break;
                        }
                        ++cursor;
                    }
                }
                if (cursor != text.size()) valid = false;
                if (!valid) {
                    // INADDR_NONE is the documented invalid-address result.
                    setDarwinErrno(state, 22);  // EINVAL
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                const uint32_t address =
                    (octets[0] << 24) | (octets[1] << 16) |
                    (octets[2] << 8) | octets[3];
                frame.generalPurpose[0] = address;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "killpg") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [state](auto& frame) {
                setDarwinErrno(state, 1);  // EPERM
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "mlock" || symbol == "munlock") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                // Guest memory is already resident host memory; mlock/munlock
                // are advisory success no-ops.
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "mknod") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [state](auto& frame) {
                setDarwinErrno(state, 78);  // ENOSYS
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "malloc_zone_claimed_address") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [state](auto& frame) {
                const uint64_t base = state->primitives.heapAddress();
                const uint64_t size = state->primitives.heapSize();
                const uint64_t pointer = frame.generalPurpose[1];
                frame.generalPurpose[0] =
                    base != 0 && pointer >= base &&
                    pointer - base < size ? 1U : 0U;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "malloc_zone_register") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                // Custom malloc zones are not supported on Win32; registration
                // is accepted but the zone is never selected.
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "malloc_make_purgeable" ||
        symbol == "malloc_make_nonpurgeable") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                // Guest heap pages are never reclaimed under memory pressure;
                // both transitions succeed as no-ops.
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "sandbox_check_by_audit_token") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                // The process is never sandboxed on Win32, so every operation
                // is allowed (sandbox_check returns 0).
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "sandbox_extension_issue_file_to_self" ||
        symbol == "sandbox_extension_issue_related_file_to_process") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                // No sandbox daemon exists; NULL is the documented failure
                // result for sandbox extension issuance.
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "sandbox_extension_release_file") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [state](auto& frame) {
                // No extension token can ever be issued on this host.
                setDarwinErrno(state, 1);  // EPERM
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "sandbox_free_error") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "sandbox_init_with_parameters") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [state](auto& frame) {
                const uint64_t errorOut = frame.generalPurpose[3];
                if (errorOut != 0) {
                    auto* slot = writableGuestBytes(frame, errorOut, sizeof(uint64_t));
                    if (slot != nullptr) {
                        const uint64_t zero = 0;
                        std::memcpy(slot, &zero, sizeof(zero));
                    }
                }
                // Applying a sandbox profile is unavailable on Win32; return
                // -1 with EPERM so callers take their documented failure path.
                setDarwinErrno(state, 1);  // EPERM
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "sandbox_note") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "sandbox_requests_integrity_protection_for_preference_domain") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "asl_new" || symbol == "asl_open") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                // Apple System Log is unavailable on Win32; NULL is the
                // documented failure result for handle creation.
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "asl_set" || symbol == "asl_send") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = ~uint64_t{0};
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "asl_close" || symbol == "asl_free") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "os_activity_create" ||
        symbol == "_os_activity_create") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [state](auto& frame) {
                frame.generalPurpose[0] = allocateDispatchToken(state);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "os_activity_scope_enter" ||
        symbol == "_os_activity_scope_enter") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                const uint64_t stateAddress = frame.generalPurpose[1];
                if (stateAddress != 0) {
                    auto* stateBytes = writableGuestBytes(
                        frame, stateAddress, 16);
                    if (stateBytes == nullptr) {
                        return core::Status::error(
                            core::StatusCode::InvalidFormat,
                            "os_activity_scope_enter state is unmapped");
                    }
                    std::memset(stateBytes, 0, 16);
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "os_activity_scope_leave" ||
        symbol == "_os_activity_scope_leave") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "OSSpinLockLock" || symbol == "OSSpinLockUnlock") {
        const bool lockOperation = symbol == "OSSpinLockLock";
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
            "malloc_type_zone_malloc", "malloc_type_zone_realloc",
            "malloc_create_zone", "malloc_set_zone_name", "malloc_zone_free",
            "atof", "atoll", "dirname_r", "fsctl", "mincore", "utime",
            "guarded_open_np", "guarded_close_np", "dyld_process_is_restricted",
            "_dispatch_is_fork_of_multithreaded_parent",
            "_dispatch_is_multithreaded",
            "os_unfair_recursive_lock_trylock", "srandomdev",
            "vm_purgable_control", "feclearexcept", "fetestexcept",
            "frexp", "ldexp", "getentropy", "imaxabs", "getpriority",
            "getsid", "setsid", "wait4", "futimens", "sched_yield",
            "_tlv_atexit", "kdebug_trace_string", "strptime",
            "res_9_ndestroy", "res_9_getservers",
            "pthread_condattr_init", "pthread_getschedparam",
            "pthread_set_qos_class_self_np", "gmtime",
            "wcslen", "mbstowcs", "wcstombs", "feof", "fileno", "fgets",
            "sprintf", "vdprintf",
        };
        for (const auto candidate : kLibcExtras) {
            if (symbol == candidate) {
                return bindDarwinLibcExtras(symbolName, bridge, state, guestAddress);
            }
        }
        static constexpr std::string_view kFileExtras[] = {
            "access", "chdir", "getcwd", "mkdir", "rmdir", "mktemp", "glob",
            "globfree", "rename",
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
            "localtime_r", "strftime", "strftime_l", "uname", "gethostname", "sysconf",
            "sysctl", "sysctlbyname", "vm_copy", "_NSGetEnviron",
            "_NSGetExecutablePath", "NXGetLocalArchInfo", "_dyld_image_count",
            "_dyld_get_image_header", "_dyld_get_image_name",
            "_dyld_get_dlopen_image_header", "dyld_program_sdk_at_least",
            "dlopen_preflight", "raise", "macho_best_slice",
            "macho_for_each_slice", "os_system_version_get_current_version",
            "_availability_version_check",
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
        // Support surface needed to run the real libc++.1/libc++abi guest
        // dylibs: ctype/wide-char extensions, stdio variants, POSIX additions
        // and the Itanium unwinder entry points.
        static constexpr std::string_view kLibcxxSupport[] = {
            "__tolower", "__toupper", "___tolower_l", "___toupper_l",
            "__maskrune", "__maskrune_l", "__ulock_wait", "__ulock_wake",
            "arc4random", "asprintf_l", "vasprintf", "catopen", "catgets",
            "catclose", "copyfile_state_alloc", "copyfile_state_free",
            "fchmodat", "fdopendir", "fputwc", "fseeko", "ftello", "ftruncate",
            "getc", "ungetc", "getwc", "ungetwc", "swprintf", "snprintf_l",
            "sscanf_l", "strerror_r", "strtof", "strtold", "strtoll_l",
            "strtoull", "strtoull_l", "mbrlen_l", "wctob_l", "wmemchr",
            "wmemcmp", "wcscoll_l", "wcsxfrm_l", "wcsnrtombs_l", "wcstod",
            "wcstof", "wcstold", "wcstol", "wcstoll", "wcstoul", "wcstoull",
            "_Unwind_RaiseException", "_Unwind_DeleteException", "_Unwind_GetIP",
            "_Unwind_GetLanguageSpecificData", "_Unwind_GetRegionStart",
            "_Unwind_SetGR", "_Unwind_SetIP", "malloc_type_aligned_alloc",
            "pthread_mutexattr_init", "pthread_mutexattr_destroy",
            "pthread_mutexattr_settype", "pthread_key_create",
            "pthread_cond_destroy", "pthread_cond_signal", "pthread_cond_broadcast",
            "setbuf", "remove", "truncate", "statvfs", "utimensat", "strftime_l",
        };
        for (const auto candidate : kLibcxxSupport) {
            if (symbol == candidate) {
                return bindDarwinLibcxxSupport(symbolName, bridge, state,
                                               guestAddress);
            }
        }
        // Strong libSystem imports of CoreSymbolicationDT and the dynamic
        // symbolication frameworks loaded with Xcode.
        static constexpr std::string_view kCoreSymbolicationExtras[] = {
            "NDR_record", "vm_page_mask", "vm_kernel_page_size",
            "_xpc_type_dictionary", "_xpc_type_array", "_xpc_type_string",
            "_xpc_type_bool", "_xpc_type_int64", "_xpc_type_uint64",
            "_xpc_type_double", "_xpc_type_uuid",
            "_xpc_error_connection_invalid", "_xpc_error_connection_interrupted",
            "printf", "puts", "putchar", "strcasecmp", "strpbrk", "strnstr",
            "strlcat", "unlink", "dup", "pread", "getwd", "getprogname",
            "madvise", "uuid_unparse", "pthread_cond_init", "pthread_setname_np",
            "pthread_threadid_np", "sandbox_check", "_os_crash",
            "_os_assert_log", "mach_error", "mach_error_string",
            "mach_host_self", "mach_task_is_self", "mach_msg_send",
            "mach_msg_server_once", "mach_port_allocate", "mach_port_get_context",
            "mach_port_insert_right", "mach_port_mod_refs", "mach_port_set_context",
            "mach_vm_allocate", "mach_vm_deallocate", "mach_vm_protect",
            "mach_vm_read_overwrite", "mach_vm_region_recurse",
            "mach_vm_remap_new", "task_info", "task_map_corpse_info_64",
            "task_read_for_pid", "task_resume", "task_resume2", "task_suspend2",
            "thread_get_state", "thread_set_exception_ports",
            "task_set_exception_ports", "host_info", "kas_info", "pid_for_task",
            "proc_name", "proc_pidinfo", "proc_pidpath", "vm_map_page_query",
            "_dyld_get_shared_cache_range", "_dyld_get_shared_cache_uuid",
            "_dyld_process_info_create", "_dyld_process_info_for_each_image",
            "_dyld_process_info_get_cache", "_dyld_process_info_get_platform",
            "_dyld_process_info_get_state", "_dyld_process_info_notify",
            "_dyld_process_info_notify_main", "_dyld_process_info_notify_release",
            "_dyld_process_info_release", "_dyld_shared_cache_real_path",
            "dyld_for_each_installed_shared_cache",
            "dyld_image_content_for_segment", "dyld_image_copy_uuid",
            "dyld_image_for_each_segment_info", "dyld_image_get_file_path",
            "dyld_image_get_installname", "dyld_is_simulator_platform",
            "dyld_process_create_for_task", "dyld_process_dispose",
            "dyld_process_snapshot_create_for_process",
            "dyld_process_snapshot_dispose",
            "dyld_process_snapshot_for_each_image",
            "dyld_process_snapshot_get_shared_cache",
            "dyld_shared_cache_copy_uuid", "dyld_shared_cache_file_path",
            "dyld_shared_cache_find_iterate_text",
            "dyld_shared_cache_for_each_file", "dyld_shared_cache_for_each_image",
            "dyld_shared_cache_get_base_address",
            "dyld_shared_cache_get_mapped_size",
            "dyld_shared_cache_is_mapped_private",
        };
        for (const auto candidate : kCoreSymbolicationExtras) {
            if (symbol == candidate) {
                return bindDarwinCoreSymbolicationExtras(symbolName, bridge,
                                                         state, guestAddress);
            }
        }
        if (symbol.starts_with("CC") || symbol.starts_with("cc") ||
            symbol.starts_with("acl_")) {
            return bindDarwinClosureExtras(symbolName, bridge, state,
                                           guestAddress);
        }
        static constexpr std::string_view kClosureExtras[] = {
            "kill", "posix_spawn_file_actions_destroy", "posix_spawn_file_actions_init", "posix_spawnattr_destroy",
            "posix_spawnattr_init", "posix_spawnattr_setflags", "posix_spawn_file_actions_adddup2", "usleep",
            "posix_spawn_file_actions_addopen", "unsetenv", "CC_SHA1", "ferror",
            "mkstemps", "getpwuid", "posix_spawn_file_actions_addclose", "arc4random_uniform",
            "mkdtemp", "os_unfair_lock_trylock", "setenv", "setvbuf",
            "sys_signame", "posix_spawnattr_setsigdefault", "posix_spawnattr_setsigmask", "csr_check",
            "fdopen", "posix_spawnattr_setbinpref_np", "mach_continuous_time", "flock",
            "getrlimit", "posix_spawn_file_actions_addinherit_np", "pthread_equal", "sigemptyset",
            "sigfillset", "CC_SHA256_Final", "CC_SHA256_Init", "CC_SHA256_Update",
            "proc_pid_rusage", "qsort_b", "reallocf", "regcomp",
            "regexec", "vm_allocate", "accept", "bind",
            "connect", "getsockname", "inet_ntop", "listen",
            "posix_spawnattr_getflags", "posix_spawnattr_setpgroup", "setsockopt", "__memset_chk",
            "getpagesize", "posix_spawn_file_actions_addchdir_np", "responsibility_spawnattrs_setdisclaim", "CC_MD5",
            "atexit", "clock_gettime_nsec_np", "fnmatch", "funopen",
            "macho_arch_name_for_cpu_type", "mkstemp", "os_unfair_lock_assert_not_owner", "task_name_for_pid",
            "uuid_generate", "turn_off_stack_logging", "turn_on_stack_logging", "__strlcpy_chk",
            "csops_audittoken", "fgetln", "getppid", "mach_get_times",
            "mach_vm_page_range_query", "macho_cpu_type_for_arch_name", "os_transaction_create", "proc_get_dirty",
            "proc_regionfilename", "sysctlnametomib", "system", "vm_kernel_page_mask",
            "vm_page_shift", "freeifaddrs", "gai_strerror", "getifaddrs",
            "kevent", "kqueue", "mach_msg", "mach_msg_destroy",
            "mach_port_extract_right", "mach_vm_region", "mach_vm_remap", "shm_unlink",
            "task_for_pid", "APP_SANDBOX_READ", "APP_SANDBOX_READ_WRITE",
            "APP_SANDBOX_MACH", "APP_SANDBOX_IOKIT_CLIENT",
            "IOS_SANDBOX_APPLICATION_GROUP", "IOS_SANDBOX_CONTAINER",
            "SANDBOX_EXTENSION_DEFAULT", "_xpc_type_data",
            "host_processor_info", "memorystatus_control", "notify_cancel", "notify_post",
            "notify_register_check", "notify_register_dispatch", "CC_MD5_Final", "CC_MD5_Init",
            "CC_MD5_Update", "CC_SHA1_Final", "CC_SHA1_Init", "CC_SHA1_Update",
            "NXGetArchInfoFromCpuType", "__memmove_chk", "__strncpy_chk", "_xpc_error_termination_imminent",
            "_xpc_event_key_name", "atexit_b", "ffsctl", "mach_port_names",
            "posix_spawnattr_set_qos_class_np", "pthread_fchdir_np", "rootless_allows_task_for_pid", "swap_fat_arch",
            "swap_fat_arch_64", "sys_siglist", "uuid_unparse_upper", "__memcpy_chk",
            "execv", "pthread_key_delete", "pwrite", "umask",
            "writev", "pthread_sigmask", "setrlimit", "backtrace_async",
            "basename_r", "timespec_get", "waitid", "backtrace_image_offsets",
            "_os_feature_enabled_impl", "SANDBOX_CHECK_NO_REPORT", "dyld_image_header_containing_address", "sandbox_container_path_for_pid",
            "posix_spawnattr_setarchpref_np", "__strcpy_chk", "_xpc_type_connection", "clearerr",
            "fgetc", "flsll", "getopt_long_only", "getpgid",
            "ledger", "mach_continuous_approximate_time", "mach_memory_info", "mach_vm_copy",
            "mach_vm_purgable_control", "mach_wait_until", "malloc_get_all_zones", "malloc_num_zones",
            "malloc_zone_unregister", "malloc_zones", "memset_pattern4", "mergesort",
            "mergesort_b", "optarg", "optind", "os_transaction_copy_description",
            "perror", "proc_list_uptrs", "regerror", "regfree",
            "strcspn", "task_generate_corpse", "thread_policy_set", "fileport_makefd",
            "fileport_makeport", "in6addr_any", "mach_ports_lookup", "mach_ports_register",
            "mig_deallocate", "setlinebuf", "shm_open", "CC_SHA256",
            "pthread_attr_getschedparam", "pthread_cond_signal_thread_np", "_launch_service_stats_copy_impl", "_xpc_type_date",
            "_xpc_type_null", "gethostuuid", "getlogin", "getpass",
            "in6addr_loopback", "kdebug_trace", "launch_service_stats_disable", "launch_service_stats_enable",
            "mach_port_request_notification", "notify_set_state", "sandbox_extension_issue_file_to_process", "socketpair",
            "task_create_identity_token", "task_get_special_port", "task_suspend", "vm_kernel_page_shift",
            "flsl", "host_statistics", "pclose", "popen",
            "recvfrom", "sendto", "unmount", "clock",
            "errx", "getpeername", "getsockopt", "inet_pton",
            "localtime", "mkostemp", "posix_spawnp", "pthread_getname_np",
            "pthread_yield_np", "recvmsg", "sendfile", "sendmsg",
            "shutdown", "sigdelset", "lchmod", "memmem",
            "__sprintf_chk", "msync", "pthread_mutexattr_setpshared", "pthread_once",
            "sigwait", "strncasecmp", "CC_SHA512", "qsort_r",
            "alarm", "fstatfs", "futimes", "getpwnam",
            "getrusage", "malloc_zone_statistics", "setpriority", "sigprocmask",
            "strsignal", "sys_icache_invalidate", "task_get_exception_ports", "wait",
            "sandbox_extension_consume", "sandbox_extension_release", "CONTAINER_PERSONA_PRIMARY", "container_error_copy_unlocalized_description",
            "container_query_create", "container_query_free", "container_query_get_last_error", "container_query_get_single_result",
            "container_query_operation_set_flags", "container_query_set_class", "container_query_set_identifiers", "container_query_set_persona_unique_string",
            "macho_arch_name_for_mach_header", "mkfifo", "_dyld_register_func_for_add_image", "__srget",
            "__swbuf", "coalition_info_resource_usage", "fchown", "host_statistics64",
            "openpty", "proc_pidfdinfo", "pthread_qos_max_parallelism", "sandbox_extension_issue_file",
            "tcgetattr", "tcsetattr", "backtrace_symbols", "lldiv",
            "rand", "notify_get_state", "proc_listallpids", "responsibility_get_responsible_for_pid",
            "_Exit", "malloc_logger", "random", "srandom",
            "fclonefileat", "_malloc_no_asl_log", "_simple_asl_log", "_simple_dprintf",
            "_simple_put", "_simple_salloc", "_simple_sfree", "_simple_sprintf",
            "_simple_string", "_simple_vdprintf", "_simple_vsprintf", "abort_with_reason",
            "mach_vm_read", "_os_assumes_log", "getfsstat", "getopt",
            "opterr", "optopt", "stackshot_capture_with_config", "stackshot_config_create",
            "stackshot_config_dealloc", "stackshot_config_get_stackshot_buffer", "stackshot_config_get_stackshot_size", "stackshot_config_set_flags",
            "strsnvisx", "uuid_compare", "uuid_copy", "uuid_generate_random",
            "uuid_is_null", "uuid_parse", "valloc",
            "os_unfair_lock_lock_with_options", "socket",
            "poll", "memset_pattern8", "mach_port_destruct", "mach_port_get_attributes",
            "mach_port_guard", "mach_port_set_mscount", "mach_port_unguard", "__strlcat_chk",
            "os_eligibility_get_domain_answer", "__darwin_check_fd_set_overflow", "__strncat_chk", "gethostbyname",
            "rand_r", "recv", "select", "send",
            "CCCryptorCreateWithMode", "CCCryptorRelease", "CCCryptorReset", "CCCryptorUpdate",
            "CCHmacFinal", "CCHmacInit", "CCHmacUpdate", "CCKeyDerivationPBKDF",
            "__snprintf_chk", "__strcat_chk", "acl_add_flag_np", "acl_add_perm",
            "acl_clear_flags_np", "acl_clear_perms", "acl_create_entry", "acl_dup",
            "acl_free", "acl_get_entry", "acl_get_fd", "acl_get_fd_np",
            "acl_get_file", "acl_get_flag_np", "acl_get_flagset_np", "acl_get_link_np",
            "acl_get_perm_np", "acl_get_permset", "acl_get_qualifier", "acl_get_tag_type",
            "acl_init", "acl_set_fd", "acl_set_fd_np", "acl_set_link_np",
            "acl_set_qualifier", "acl_set_tag_type", "ctime_r", "fchdir",
            "fchflags", "flistxattr", "fpathconf", "fremovexattr",
            "isalnum", "isdigit", "isprint", "isspace",
            "isupper", "lchflags", "lchown", "linkat",
            "lutimes", "mbr_gid_to_uuid", "mbr_uid_to_uuid", "mbr_uuid_to_id",
            "mkdirat", "mkfifoat", "mknodat", "mktime",
            "pathconf", "readlinkat", "strspn", "strtoimax",
            "symlinkat", "timegm", "tolower", "wcschr",
            "wcscpy", "wmemmove",
            "dyld_get_prog_image_header", "_dyld_get_prog_image_header", "dyld_get_program_sdk_version", "dyld_program_minos_at_least", "CC_SHA384", "CC_SHA384_Init", "CC_SHA384_Update", "CC_SHA384_Final", "CC_SHA512_Init", "CC_SHA512_Update", "CC_SHA512_Final",
            "clonefile", "fgetattrlist", "fsetattrlist", "setattrlist", "mbr_sid_to_string", "mbr_sid_to_uuid", "mbr_string_to_sid", "mbr_uuid_to_sid", "realpath$DARWIN_EXTSN",
            "malloc_type_valloc", "map_to_curve_sswu",
            "__mac_syscall",
            "pthread_get_qos_class_np", "readdir_r",
        };
        for (const auto candidate : kClosureExtras) {
            if (symbol == candidate) {
                return bindDarwinClosureExtras(symbolName, bridge, state,
                                               guestAddress);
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
        symbol == "OBJC_METACLASS_$_OS_dispatch_queue" ||
        symbol == "OBJC_CLASS_$_OS_dispatch_queue_serial" ||
        symbol == "OBJC_METACLASS_$_OS_dispatch_queue_serial" ||
        symbol == "OBJC_CLASS_$_OS_dispatch_io" ||
        symbol == "OBJC_METACLASS_$_OS_dispatch_io" ||
        symbol == "OBJC_CLASS_$_OS_dispatch_data" ||
        symbol == "OBJC_METACLASS_$_OS_dispatch_data" ||
        symbol == "OBJC_CLASS_$_OS_dispatch_queue_serial_executor" ||
        symbol == "OBJC_METACLASS_$_OS_dispatch_queue_serial_executor" ||
        symbol == "OBJC_CLASS_$_OS_dispatch_source" ||
        symbol == "OBJC_METACLASS_$_OS_dispatch_source") {
        const bool metaclass = symbol.starts_with("OBJC_METACLASS_$_");
        const std::string_view classPrefix =
            metaclass ? "OBJC_METACLASS_$_" : "OBJC_CLASS_$_";
        const std::string className(symbol.substr(classPrefix.size()));
        void* cls = nullptr;
        const auto status = objc::ensureWindowsHostClass(
            className, "NSObject", cls);
        if (!status) return status;
        if (metaclass) cls = objc::nativeMetaClass(className);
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
    if (symbol.starts_with("xpc_") || symbol.starts_with("_xpc_")) {
        return bindXpc(symbolName, bridge, state, guestAddress);
    }
    if (symbol == "_Block_copy" || symbol == "_Block_release" ||
        symbol == "_Block_object_assign" || symbol == "_Block_object_dispose") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [symbol, state](auto& frame) -> core::Status {
                if (symbol == "_Block_copy") {
                    const uint64_t block = frame.generalPurpose[0];
                    if (block != 0 &&
                        readableGuestBytes(frame, block, kBlockLayoutHeaderSize) != nullptr) {
                        uint64_t result = 0;
                        const auto status =
                            win32LibSystemCopyGuestBlock(state, frame, block, result);
                        if (!status) return status;
                        frame.generalPurpose[0] = result;
                    } else {
                        frame.generalPurpose[0] = reinterpret_cast<uint64_t>(
                            objc::copyWindowsBlock(
                                reinterpret_cast<const void*>(block)));
                    }
                } else if (symbol == "_Block_release") {
                    const uint64_t block = frame.generalPurpose[0];
                    if (block != 0 &&
                        readableGuestBytes(frame, block, kBlockLayoutHeaderSize) != nullptr) {
                        const auto status =
                            win32LibSystemReleaseGuestBlock(state, frame, block);
                        if (!status) return status;
                    } else {
                        objc::releaseWindowsBlock(
                            reinterpret_cast<const void*>(block));
                    }
                } else if (symbol == "_Block_object_assign") {
                    const uint64_t destination = frame.generalPurpose[0];
                    const uint64_t object = frame.generalPurpose[1];
                    const int flags = static_cast<int>(frame.generalPurpose[2]);
                    const bool isByref = (flags & 8) != 0;
                    const bool isWeak = (flags & 16) != 0;
                    const bool isBlockField = (flags & 7) == 7;
                    const bool isObjectField =
                        (flags & 3) == 3 && (flags & 128) == 0;
                    if (isByref) {
                        uint64_t value = 0;
                        if (destination == 0) return core::Status::ok();
                        if (object != 0) {
                            constexpr size_t kByrefHeaderSize = 40;
                            constexpr uint32_t kBlockNeedsFree = 1U << 24U;
                            constexpr uint32_t kByrefHasCopyDispose = 1U << 25U;
                            const auto* header = readableGuestBytes(
                                frame, object, kByrefHeaderSize);
                            if (header == nullptr) {
                                return core::Status::error(
                                    core::StatusCode::InvalidFormat,
                                    "_Block_object_assign byref is unmapped");
                            }
                            uint64_t forwarding = 0;
                            uint32_t byrefFlags = 0;
                            uint32_t byrefSize = 0;
                            uint64_t keepHelper = 0;
                            std::memcpy(&forwarding, header + 8, 8);
                            std::memcpy(&byrefFlags, header + 16, 4);
                            std::memcpy(&byrefSize, header + 20, 4);
                            std::memcpy(&keepHelper, header + 24, 8);
                            if (forwarding == 0) forwarding = object;
                            if (forwarding != object) {
                                const auto* forwardedHeader =
                                    readableGuestBytes(frame, forwarding,
                                                       kByrefHeaderSize);
                                if (forwardedHeader == nullptr) {
                                    return core::Status::error(
                                        core::StatusCode::InvalidFormat,
                                        "_Block_object_assign byref forwarding is unmapped");
                                }
                                std::memcpy(&byrefFlags,
                                            forwardedHeader + 16, 4);
                                std::memcpy(&byrefSize,
                                            forwardedHeader + 20, 4);
                                std::memcpy(&keepHelper,
                                            forwardedHeader + 24, 8);
                            }
                            if ((byrefFlags & kBlockNeedsFree) == 0) {
                                if (byrefSize < kByrefHeaderSize ||
                                    byrefSize > kBlockMaxGuestSize) {
                                    return core::Status::error(
                                        core::StatusCode::InvalidFormat,
                                        "_Block_object_assign byref size is invalid");
                                }
                                const uint64_t copy = win32LibSystemAllocateGuestMemory(
                                    state, static_cast<size_t>(byrefSize), 16);
                                if (copy == 0) {
                                    return core::Status::error(
                                        core::StatusCode::ResourceExhausted,
                                        "_Block_object_assign byref heap allocation failed");
                                }
                                auto* output = writableGuestBytes(
                                    frame, copy, static_cast<size_t>(byrefSize));
                                const auto* source = readableGuestBytes(
                                    frame, forwarding,
                                    static_cast<size_t>(byrefSize));
                                if (output == nullptr || source == nullptr) {
                                    (void)win32LibSystemReleaseGuestMemory(
                                        state, copy);
                                    return core::Status::error(
                                        core::StatusCode::InvalidFormat,
                                        "_Block_object_assign byref copy is unmapped");
                                }
                                std::memcpy(output, source,
                                            static_cast<size_t>(byrefSize));
                                uint64_t mallocClass = 0;
                                if (const auto storage =
                                        objc::windowsHostBlockClassStorage(
                                            "_NSConcreteMallocBlock");
                                    storage.has_value() && *storage != 0) {
                                    mallocClass = *storage;
                                }
                                if (mallocClass != 0) {
                                    std::memcpy(output, &mallocClass, 8);
                                }
                                std::memcpy(output + 8, &copy, 8);
                                const uint32_t copyFlags =
                                    (byrefFlags & ~0xfffeU) |
                                    kBlockNeedsFree | 2U;
                                std::memcpy(output + 16, &copyFlags, 4);
                                if ((copyFlags & kByrefHasCopyDispose) != 0 &&
                                    keepHelper != 0) {
                                    std::array<uint64_t, 8> arguments{};
                                    arguments[0] = copy;
                                    arguments[1] = forwarding;
                                    uint64_t ignored = 0;
                                    const auto status =
                                        invokeWin32GuestFunctionArgs(
                                            state, keepHelper, arguments, 2,
                                            ignored);
                                    if (!status) {
                                        (void)win32LibSystemReleaseGuestMemory(
                                            state, copy);
                                        return status;
                                    }
                                }
                                if (auto* sourceForwarding =
                                        writableGuestBytes(frame, object + 8, 8);
                                    sourceForwarding != nullptr) {
                                    std::memcpy(sourceForwarding, &copy, 8);
                                }
                                value = copy;
                            } else {
                                uint32_t count = byrefFlags & 0xfffeU;
                                if (count <= 0xfff0U) count += 2U;
                                const uint32_t nextFlags =
                                    (byrefFlags & ~0xfffeU) | count;
                                if (auto* flagsSlot = writableGuestBytes(
                                        frame, forwarding + 16, 4);
                                    flagsSlot != nullptr) {
                                    std::memcpy(flagsSlot, &nextFlags, 4);
                                }
                                value = forwarding;
                            }
                        }
                        auto* out = writableGuestBytes(
                            frame, destination, sizeof(value));
                        if (out == nullptr) {
                            return core::Status::error(
                                core::StatusCode::InvalidFormat,
                                "_Block_object_assign destination is unmapped");
                        }
                        std::memcpy(out, &value, sizeof(value));
                        return core::Status::ok();
                    }
                    bool guestHandled = false;
                    if (destination != 0 &&
                        writableGuestBytes(frame, destination, sizeof(uint64_t)) !=
                            nullptr) {
                        const auto store = [&](uint64_t value) {
                            auto* out = writableGuestBytes(
                                frame, destination, sizeof(value));
                            if (out != nullptr) {
                                std::memcpy(out, &value, sizeof(value));
                            }
                        };
                        if (isWeak) {
                            store(object);
                            guestHandled = true;
                        } else if (isBlockField) {
                            if (object == 0) {
                                store(0);
                                guestHandled = true;
                            } else if (readableGuestBytes(
                                           frame, object,
                                           kBlockLayoutHeaderSize) != nullptr) {
                                uint64_t copied = 0;
                                const auto status = win32LibSystemCopyGuestBlock(
                                    state, frame, object, copied);
                                if (!status) return status;
                                store(copied);
                                guestHandled = true;
                            }
                        } else if (isObjectField) {
                            uint64_t retained = object;
                            if (object != 0 &&
                                !objc::retainWindowsHostObject(object, retained)) {
                                retained = object;
                            }
                            store(retained);
                            guestHandled = true;
                        }
                    }
                    if (!guestHandled) {
                        objc::assignWindowsBlockObject(
                            reinterpret_cast<void*>(destination),
                            reinterpret_cast<const void*>(object), flags);
                    }
                } else {
                    const uint64_t object = frame.generalPurpose[0];
                    const int flags = static_cast<int>(frame.generalPurpose[1]);
                    const bool isByref = (flags & 8) != 0;
                    const bool isWeak = (flags & 16) != 0;
                    const bool isBlockField = (flags & 7) == 7;
                    const bool isObjectField =
                        (flags & 3) == 3 && (flags & 128) == 0;
                    if (isByref) {
                        if (object == 0) return core::Status::ok();
                        constexpr size_t kByrefHeaderSize = 40;
                        constexpr uint32_t kBlockNeedsFree = 1U << 24U;
                        constexpr uint32_t kByrefHasCopyDispose = 1U << 25U;
                        const auto* header = readableGuestBytes(
                            frame, object, kByrefHeaderSize);
                        if (header == nullptr) return core::Status::ok();
                        uint64_t forwarding = 0;
                        uint32_t byrefFlags = 0;
                        std::memcpy(&forwarding, header + 8, 8);
                        std::memcpy(&byrefFlags, header + 16, 4);
                        if (forwarding == 0) forwarding = object;
                        if (forwarding != object) {
                            const auto* forwardedHeader =
                                readableGuestBytes(frame, forwarding,
                                                   kByrefHeaderSize);
                            if (forwardedHeader != nullptr) {
                                std::memcpy(&byrefFlags,
                                            forwardedHeader + 16, 4);
                            }
                        }
                        if ((byrefFlags & kBlockNeedsFree) == 0) {
                            return core::Status::ok();
                        }
                        uint32_t count = byrefFlags & 0xfffeU;
                        count = count >= 2U ? count - 2U : 0U;
                        const uint32_t nextFlags =
                            (byrefFlags & ~0xfffeU) | count;
                        if (auto* flagsSlot = writableGuestBytes(
                                frame, forwarding + 16, 4);
                            flagsSlot != nullptr) {
                            std::memcpy(flagsSlot, &nextFlags, 4);
                        }
                        if (count == 0) {
                            if ((byrefFlags & kByrefHasCopyDispose) != 0) {
                                const auto* forwardedHeader =
                                    readableGuestBytes(frame, forwarding,
                                                       kByrefHeaderSize);
                                uint64_t destroyHelper = 0;
                                if (forwardedHeader != nullptr) {
                                    std::memcpy(&destroyHelper,
                                                forwardedHeader + 32, 8);
                                }
                                if (destroyHelper != 0) {
                                    std::array<uint64_t, 8> arguments{};
                                    arguments[0] = forwarding;
                                    uint64_t ignored = 0;
                                    const auto status =
                                        invokeWin32GuestFunctionArgs(
                                            state, destroyHelper, arguments, 1,
                                            ignored);
                                    if (!status) return status;
                                }
                            }
                            (void)win32LibSystemReleaseGuestMemory(state,
                                                                   forwarding);
                        }
                        return core::Status::ok();
                    }
                    bool guestHandled = false;
                    if (object != 0) {
                        if (isWeak) {
                            guestHandled = true;
                        } else if (isBlockField &&
                                   readableGuestBytes(
                                       frame, object,
                                       kBlockLayoutHeaderSize) != nullptr) {
                            const auto status = win32LibSystemReleaseGuestBlock(
                                state, frame, object);
                            if (!status) return status;
                            guestHandled = true;
                        } else if (isObjectField &&
                                   objc::releaseWindowsHostObject(object)) {
                            guestHandled = true;
                        } else if (isObjectField) {
                            // Guest-memory objects use no-op ARC in this runtime.
                            guestHandled = true;
                        }
                    }
                    if (!guestHandled) {
                        objc::disposeWindowsBlockObject(
                            reinterpret_cast<const void*>(object), flags);
                    }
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
        symbol == "pthread_attr_setscope" ||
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
    if (symbol == "fopen" || symbol == "fopen$DARWIN_EXTSN" ||
        symbol == "fclose" || symbol == "fread" ||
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
            [state](auto& frame) {
                std::string formatted;
                auto formatStatus = formatGuestVarArgs(
                    frame, frame.generalPurpose[2], frame.generalPurpose[3],
                    formatted);
                if (!formatStatus) {
                    setDarwinErrno(state, kDarwinEINVAL);
                    frame.generalPurpose[0] = ~uint64_t{0};
                    return core::Status::ok();
                }
                const uint64_t buffer = frame.generalPurpose[0];
                const size_t size = static_cast<size_t>(frame.generalPurpose[1]);
                if (size != 0) {
                    if (buffer == 0) {
                        setDarwinErrno(state, kDarwinEINVAL);
                        frame.generalPurpose[0] = ~uint64_t{0};
                        return core::Status::ok();
                    }
                    const size_t writable = std::min(size, formatted.size() + 1U);
                    auto* destination =
                        writableGuestBytes(frame, buffer, writable);
                    if (destination == nullptr) {
                        setDarwinErrno(state, kDarwinEINVAL);
                        frame.generalPurpose[0] = ~uint64_t{0};
                        return core::Status::ok();
                    }
                    const size_t copied =
                        std::min(size - 1U, formatted.size());
                    if (copied != 0) {
                        std::memcpy(destination, formatted.data(), copied);
                    }
                    destination[copied] = '\0';
                }
                frame.generalPurpose[0] =
                    formatted.size() > static_cast<size_t>(INT_MAX)
                        ? ~uint64_t{0} : formatted.size();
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
    if (symbol == "fscanf" || symbol == "vfscanf" || symbol == "scanf" ||
        symbol == "__isoc99_fscanf") {
        // Varargs scanf cannot be consumed safely from the bridge frame. Fail
        // closed with EOF so callers take their input-error fallback path.
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = ~uint64_t{0};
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
        if (symbol == "_dispatch_data_destructor_vm_deallocate") {
            return bindToken(reinterpret_cast<uint64_t>(
                &state->dispatchDataDestructorVmDeallocate));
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
            "_dispatch_source_type_data_replace",
            "_dispatch_source_type_exclaves_notification",
            "_dispatch_source_type_memorypressure",
            "_dispatch_source_type_interval", "_dispatch_source_type_vm",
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
    if (symbol == "getsectiondata" || symbol == "getsegmentdata") {
        const std::string ownedSymbol(symbol);
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [ownedSymbol](auto& frame) {
                const std::string& symbol = ownedSymbol;
                const uint64_t headerAddress = frame.generalPurpose[0];
                const uint64_t sizeAddress = symbol == "getsectiondata"
                    ? frame.generalPurpose[3] : frame.generalPurpose[2];
                auto writeSize = [&](uint64_t value) {
                    if (sizeAddress == 0) return;
                    auto* sizeBytes = writableGuestBytes(
                        frame, sizeAddress, sizeof(uint64_t));
                    if (sizeBytes != nullptr) {
                        std::memcpy(sizeBytes, &value, sizeof(value));
                    }
                };
                writeSize(0);
                frame.generalPurpose[0] = 0;
                if (headerAddress == 0) return core::Status::ok();
                std::string segmentName;
                auto status = readGuestCString(
                    frame, frame.generalPurpose[1], segmentName,
                    "Mach-O segment name");
                if (!status) return core::Status::ok();
                std::string sectionName;
                if (symbol == "getsectiondata") {
                    status = readGuestCString(
                        frame, frame.generalPurpose[2], sectionName,
                        "Mach-O section name");
                    if (!status) return core::Status::ok();
                }

                if (std::getenv("MOSAIC_TRACE_LOADIMAGE")) {
                    std::fprintf(stderr,
                        "[MosaicLoadImage] %.*s header=%llx seg=%s sect=%s\n",
                        static_cast<int>(symbol.size()), symbol.data(),
                        static_cast<unsigned long long>(headerAddress),
                        segmentName.c_str(),
                        symbol == "getsectiondata" ? sectionName.c_str() : "");
                }
                const auto* headerBytes = readableGuestBytes(
                    frame, headerAddress, 32);
                if (headerBytes == nullptr) return core::Status::ok();
                uint32_t magic = 0;
                uint32_t ncmds = 0;
                uint32_t sizeofcmds = 0;
                std::memcpy(&magic, headerBytes, sizeof(magic));
                std::memcpy(&ncmds, headerBytes + 16, sizeof(ncmds));
                std::memcpy(&sizeofcmds, headerBytes + 20, sizeof(sizeofcmds));
                if (magic != 0xfeedfacfU || sizeofcmds == 0 ||
                    sizeofcmds > (16U << 20)) {
                    if (std::getenv("MOSAIC_TRACE_LOADIMAGE")) {
                        std::fprintf(stderr,
                            "[MosaicLoadImage] invalid header magic=%x cmds=%u\n",
                            magic, sizeofcmds);
                    }
                    return core::Status::ok();
                }
                std::vector<uint8_t> commands;
                status = copyGuestBytes(frame, headerAddress + 32, sizeofcmds,
                                        commands, "Mach-O load commands");
                if (!status) return core::Status::ok();

                auto nameEquals = [](const uint8_t* field,
                                     const std::string& expected) {
                    size_t length = 0;
                    while (length < 16 && field[length] != 0) ++length;
                    return expected.size() == length &&
                           std::memcmp(field, expected.data(), length) == 0;
                };
                struct SegmentView {
                    uint64_t vmaddr = 0;
                    uint64_t vmsize = 0;
                    uint64_t fileoff = 0;
                    uint64_t filesize = 0;
                    uint32_t nsects = 0;
                    size_t sectionsOffset = 0;
                };
                std::vector<SegmentView> segments;
                bool haveHeaderSegment = false;
                uint64_t headerVmaddr = 0;
                size_t cursor = 0;
                for (uint32_t commandIndex = 0;
                     commandIndex < ncmds && cursor + 8 <= commands.size();
                     ++commandIndex) {
                    uint32_t command = 0;
                    uint32_t commandSize = 0;
                    std::memcpy(&command, commands.data() + cursor, 4);
                    std::memcpy(&commandSize, commands.data() + cursor + 4, 4);
                    if (commandSize < 8 ||
                        commandSize > commands.size() - cursor) break;
                    if (command == 0x19 && commandSize >= 72) {
                        SegmentView view;
                        std::memcpy(&view.vmaddr, commands.data() + cursor + 24, 8);
                        std::memcpy(&view.vmsize, commands.data() + cursor + 32, 8);
                        std::memcpy(&view.fileoff, commands.data() + cursor + 40, 8);
                        std::memcpy(&view.filesize, commands.data() + cursor + 48, 8);
                        std::memcpy(&view.nsects, commands.data() + cursor + 64, 4);
                        view.sectionsOffset = cursor + 72;
                        // __PAGEZERO also has fileoff 0 on main executables; the
                        // segment that actually contains the Mach-O header is the
                        // non-empty one.
                        if (view.fileoff == 0 && view.filesize != 0 &&
                            !haveHeaderSegment) {
                            haveHeaderSegment = true;
                            headerVmaddr = view.vmaddr;
                        }
                        segments.push_back(view);
                    }
                    cursor += commandSize;
                }
                if (!haveHeaderSegment) return core::Status::ok();
                auto runtimeAddress = [&](uint64_t vmaddr) {
                    return headerAddress + (vmaddr - headerVmaddr);
                };
                cursor = 0;
                for (uint32_t commandIndex = 0;
                     commandIndex < ncmds && cursor + 8 <= commands.size();
                     ++commandIndex) {
                    uint32_t command = 0;
                    uint32_t commandSize = 0;
                    std::memcpy(&command, commands.data() + cursor, 4);
                    std::memcpy(&commandSize, commands.data() + cursor + 4, 4);
                    if (commandSize < 8 ||
                        commandSize > commands.size() - cursor) break;
                    if (command == 0x19 && commandSize >= 72 &&
                        nameEquals(commands.data() + cursor + 8, segmentName)) {
                        if (symbol == "getsegmentdata") {
                            uint64_t vmaddr = 0;
                            uint64_t vmsize = 0;
                            std::memcpy(&vmaddr, commands.data() + cursor + 24, 8);
                            std::memcpy(&vmsize, commands.data() + cursor + 32, 8);
                            if (vmaddr >= headerVmaddr) {
                                frame.generalPurpose[0] = runtimeAddress(vmaddr);
                                writeSize(vmsize);
                            }
                            return core::Status::ok();
                        }
                        uint32_t nsects = 0;
                        std::memcpy(&nsects, commands.data() + cursor + 64, 4);
                        const size_t bounded = std::min<size_t>(
                            nsects, (commandSize - 72) / 80);
                        for (size_t sectionIndex = 0;
                             sectionIndex < bounded; ++sectionIndex) {
                            const uint8_t* section = commands.data() + cursor + 72 +
                                                     sectionIndex * 80;
                            if (!nameEquals(section, sectionName)) continue;
                            uint64_t address = 0;
                            uint64_t size = 0;
                            std::memcpy(&address, section + 32, 8);
                            std::memcpy(&size, section + 40, 8);
                            if (address < headerVmaddr) return core::Status::ok();
                            frame.generalPurpose[0] = runtimeAddress(address);
                            writeSize(size);
                            if (std::getenv("MOSAIC_TRACE_LOADIMAGE")) {
                                std::fprintf(stderr,
                                    "[MosaicLoadImage] -> %llx size=%llu\n",
                                    static_cast<unsigned long long>(
                                        frame.generalPurpose[0]),
                                    static_cast<unsigned long long>(size));
                            }
                            return core::Status::ok();
                        }
                        return core::Status::ok();
                    }
                    cursor += commandSize;
                }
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
                if (std::getenv("MOSAIC_TRACE_MEM") != nullptr) {
                    std::fprintf(stderr, "[MosaicMunmap] addr=0x%llx size=0x%llx\n",
                                 static_cast<unsigned long long>(frame.generalPurpose[0]),
                                 static_cast<unsigned long long>(frame.generalPurpose[1]));
                    std::fflush(stderr);
                }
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
