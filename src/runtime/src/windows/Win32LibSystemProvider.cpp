// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32LibSystemProvider.h"

#if defined(_WIN32)

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <io.h>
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
#include <utility>
#include <vector>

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
};

struct Win32LibSystemProviderState {
    Win32LibSystemProviderState() : primitivesStatus(primitives.initialize()) {
        xpcErrorDescriptionSlot = reinterpret_cast<uint64_t>(xpcErrorDescriptionText);
        timezoneData.refresh();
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
    uint64_t nextDispatchToken = 0x51510001ULL;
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
    Win32GuestDynamicLinker dynamicLinker;
};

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
    data.resolverStateAddress = reinterpret_cast<uint64_t>(&state->resolverState);
    data.resolverStateSize = sizeof(state->resolverState);
    return data;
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

bool isWin32LibSystemInstallName(std::string_view installName) noexcept {
    const auto slash = installName.find_last_of("/\\");
    const auto base = slash == std::string_view::npos
        ? installName : installName.substr(slash + 1);
    return base == "libSystem.B.dylib" || base == "libSystem.dylib" ||
           base == "libresolv.9.dylib" || base == "libresolv.dylib" ||
           base == "libresolv" || base == "MSys";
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
        symbol == "pthread_attr_setschedparam") {
        return bindPThreadAttr(symbolName, bridge, state, guestAddress);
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
    handled = false;
    return core::Status::ok();
}

}  // namespace mosaic::runtime::detail

#endif
