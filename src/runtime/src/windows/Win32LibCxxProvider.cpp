// Mosaic - Win32 libc++ runtime surface for translated Darwin guests.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32LibCxxProvider.h"

#if defined(_WIN32)

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <intrin.h>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

#include <mosaic/core/Log.h>
#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>

#include "Win32LibSystemProvider.h"
#include "Win32ProviderBridge.h"
#include "Win32ProviderMemory.h"

namespace mosaic::runtime::detail {
namespace {

constexpr size_t kStringBytes = 24;
constexpr size_t kShortCapacity = 23;
constexpr size_t kNewAlignment = 16;
constexpr size_t kMaximumGuestString = 1U << 20;
constexpr uint64_t kContinueUnwind = 6;

std::string_view bareSymbol(std::string_view symbol) noexcept {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}

struct Heap {
    std::shared_ptr<Win32LibSystemProviderState> state;

    uint64_t allocate(size_t size, size_t alignment = kNewAlignment) const {
        if (!state) return 0;
        if (size == 0) size = 1;
        return win32LibSystemAllocateGuestMemory(state, size, alignment);
    }
    void release(uint64_t address) const {
        if (state && address != 0) {
            (void)win32LibSystemReleaseGuestMemory(state, address);
        }
    }
};

// Host-side synchronization primitives keyed by the guest object address.
// A guest std::mutex / std::condition_variable is a fixed-size pthread
// structure (64 / 48 bytes on Darwin arm64) that Mosaic never inspects; it
// only passes the same address back to lock/unlock/wait/notify.
struct LibCxxOnceState {
    std::mutex mutex;
    std::condition_variable condition;
    bool running = false;
    bool done = false;
};

struct LibCxxConditionState {
    std::condition_variable condition;
};

struct LibCxxSyncState {
    std::mutex mutex;
    std::unordered_map<uint64_t, std::shared_ptr<std::mutex>> mutexes;
    std::unordered_map<uint64_t, std::shared_ptr<LibCxxConditionState>> conditions;
    std::unordered_map<uint64_t, std::shared_ptr<LibCxxOnceState>> onceFlags;
};

LibCxxSyncState& libCxxSyncState() {
    static auto* state = new LibCxxSyncState;
    return *state;
}

std::shared_ptr<std::mutex> libCxxMutexFor(uint64_t address, bool create) {
    if (address == 0) return nullptr;
    auto& sync = libCxxSyncState();
    std::lock_guard lock(sync.mutex);
    auto it = sync.mutexes.find(address);
    if (it != sync.mutexes.end()) return it->second;
    if (!create) return nullptr;
    auto value = std::make_shared<std::mutex>();
    sync.mutexes.emplace(address, value);
    return value;
}

std::shared_ptr<LibCxxConditionState> libCxxConditionFor(uint64_t address,
                                                         bool create) {
    if (address == 0) return nullptr;
    auto& sync = libCxxSyncState();
    std::lock_guard lock(sync.mutex);
    auto it = sync.conditions.find(address);
    if (it != sync.conditions.end()) return it->second;
    if (!create) return nullptr;
    auto value = std::make_shared<LibCxxConditionState>();
    sync.conditions.emplace(address, value);
    return value;
}

std::shared_ptr<LibCxxOnceState> libCxxOnceFor(uint64_t address) {
    if (address == 0) return nullptr;
    auto& sync = libCxxSyncState();
    std::lock_guard lock(sync.mutex);
    auto& slot = sync.onceFlags[address];
    if (!slot) slot = std::make_shared<LibCxxOnceState>();
    return slot;
}

// libc++ std::string representation on little-endian arm64 without
// _LIBCPP_ABI_ALTERNATE_STRING_LAYOUT:
//   long:  word0 = capacity/2 << 1 | 1, word1 = size, word2 = data
//   short: byte0 = size << 1, data at offset 1 (23 bytes)
bool isLong(uint64_t header) noexcept { return (header & 1U) != 0; }

size_t guestStringSize(const uint64_t* words) noexcept {
    return isLong(words[0]) ? static_cast<size_t>(words[1])
                            : static_cast<size_t>(words[0] >> 1);
}

size_t guestStringCapacity(const uint64_t* words) noexcept {
    return isLong(words[0]) ? static_cast<size_t>(words[0] >> 1) * 2
                            : kShortCapacity;
}

const uint8_t* guestStringData(const uint64_t* words) noexcept {
    return isLong(words[0]) ? reinterpret_cast<const uint8_t*>(words[2])
                            : reinterpret_cast<const uint8_t*>(words) + 1;
}

bool readGuestStringObject(const uint64_t* words, std::string& out) {
    const size_t size = guestStringSize(words);
    if (size > kMaximumGuestString) return false;
    if (size == 0) {
        out.clear();
        return true;
    }
    out.assign(reinterpret_cast<const char*>(guestStringData(words)), size);
    return true;
}

core::Status ensureStringCapacity(const Heap& heap, uint64_t* words,
                                  size_t requested) {
    if (requested <= guestStringCapacity(words)) return core::Status::ok();

    std::string content;
    if (!readGuestStringObject(words, content)) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "libc++ string object has an invalid size");
    }
    size_t capacity = std::max<size_t>(requested, 24U);
    capacity = (capacity + 1U) & ~size_t{1U};
    const uint64_t buffer = heap.allocate(capacity + 1U);
    if (buffer == 0) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "libc++ string allocation failed");
    }
    if (isLong(words[0])) heap.release(words[2]);
    words[0] = ((capacity / 2U) << 1) | 1U;
    words[1] = content.size();
    words[2] = buffer;
    auto* data = reinterpret_cast<uint8_t*>(buffer);
    std::memcpy(data, content.data(), content.size());
    data[content.size()] = 0;
    return core::Status::ok();
}

core::Status writeStringObject(const Heap& heap, uint64_t* words,
                               std::string_view text) {
    if (text.size() <= kShortCapacity) {
        if (isLong(words[0])) heap.release(words[2]);
        std::memset(words, 0, kStringBytes);
        words[0] = static_cast<uint64_t>(text.size()) << 1;
        if (!text.empty()) {
            std::memcpy(reinterpret_cast<uint8_t*>(words) + 1, text.data(),
                        text.size());
        }
        return core::Status::ok();
    }
    auto status = ensureStringCapacity(heap, words, text.size());
    if (!status) return status;
    words[1] = text.size();
    auto* data = reinterpret_cast<uint8_t*>(words[2]);
    std::memcpy(data, text.data(), text.size());
    data[text.size()] = 0;
    return core::Status::ok();
}

uint64_t* writableStringObject(exec::AArch64GuestServiceCallFrame& frame,
                               uint64_t address) {
    return reinterpret_cast<uint64_t*>(
        writableGuestBytes(frame, address, kStringBytes));
}

const uint64_t* readableStringObject(exec::AArch64GuestServiceCallFrame& frame,
                                     uint64_t address) {
    return reinterpret_cast<const uint64_t*>(
        readableGuestBytes(frame, address, kStringBytes));
}

bool readGuestBytesString(exec::AArch64GuestServiceCallFrame& frame,
                          uint64_t address, size_t size, std::string& out) {
    if (size > kMaximumGuestString) return false;
    if (size == 0) {
        out.clear();
        return true;
    }
    const auto* bytes = readableGuestBytes(frame, address, size);
    if (bytes == nullptr) return false;
    out.assign(reinterpret_cast<const char*>(bytes), size);
    return true;
}

bool readGuestCString(exec::AArch64GuestServiceCallFrame& frame,
                      uint64_t address, std::string& out) {
    if (address == 0) return false;
    for (const auto& region : frame.memory) {
        if (region.hostBase == nullptr ||
            !exec::hasAccess(region.access, exec::GuestMemoryAccess::Read) ||
            address < region.guestBase) {
            continue;
        }
        const uint64_t offset = address - region.guestBase;
        if (offset >= region.size) continue;
        const size_t available = region.size - static_cast<size_t>(offset);
        const size_t limit = std::min(available, kMaximumGuestString);
        const auto* start = reinterpret_cast<const char*>(
            region.hostBase + static_cast<size_t>(offset));
        const void* end = std::memchr(start, '\0', limit);
        if (end == nullptr) continue;
        out.assign(start, static_cast<const char*>(end));
        return true;
    }
    return false;
}

// libc++abi's RTTI objects and vtables are data symbols. The guest reaches
// them through two-level binds, so they must exist as guest-addressable
// memory before the first image that imports them is fixed up. The objects
// below follow the Itanium C++ ABI layout used by libc++abi (release/21.x):
// type_info is {vptr, name}; __class_type_info adds no data; the vtables
// carry {offset-to-top, typeinfo, dtor D1, dtor D0, ...virtuals}. Virtual
// entry points are host-call trampolines. Dynamic-cast searches and virtual
// destructors of these objects are conservative: they never re-enter guest
// code and are documented at each handler.
constexpr size_t kAbiBlockBytes = 4096;

struct AbiBlockWriter {
    uint8_t* base = nullptr;
    size_t used = 0;

    uint64_t allocate(size_t bytes) {
        const size_t offset = (used + 7U) & ~size_t{7U};
        if (offset > kAbiBlockBytes || bytes > kAbiBlockBytes - offset) {
            return 0;
        }
        used = offset + bytes;
        return reinterpret_cast<uint64_t>(base + offset);
    }
    void word(uint64_t address, uint64_t value) const {
        if (address == 0) return;
        std::memcpy(reinterpret_cast<void*>(address), &value, sizeof(value));
    }
    uint64_t cstring(std::string_view text) {
        const uint64_t address = allocate(text.size() + 1U);
        if (address == 0) return 0;
        std::memcpy(reinterpret_cast<void*>(address), text.data(), text.size());
        return address;
    }
};

// Builds the guest-resident libc++abi RTTI block once per process. The caller
// must hold abi.mutex; on failure the map stays empty so the resolver reports
// the import as untyped instead of publishing a half-built vtable.
core::Status buildWin32LibCxxAbiDataLocked(
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    exec::AArch64HostCallBridge& bridge, Win32LibCxxAbiState& abi) {
    if (abi.ready) return core::Status::ok();
    const uint64_t blockAddress =
        win32LibSystemAllocateGuestMemory(state, kAbiBlockBytes, 16);
    if (blockAddress == 0) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "libc++abi RTTI block allocation failed");
    }
    AbiBlockWriter writer{reinterpret_cast<uint8_t*>(blockAddress), 0};

    const uint64_t nameTypeInfo = writer.cstring("St9type_info");
    const uint64_t nameException = writer.cstring("St9exception");
    const uint64_t nameBadAlloc = writer.cstring("St9bad_alloc");
    const uint64_t nameBadArray = writer.cstring("St20bad_array_new_length");
    const uint64_t nameLogicError = writer.cstring("St11logic_error");
    const uint64_t nameLengthError = writer.cstring("St12length_error");
    const uint64_t nameSharedWeak =
        writer.cstring("NSt3__119__shared_weak_countE");    const uint64_t nameClassInfo =
        writer.cstring("N10__cxxabiv117__class_type_infoE");
    const uint64_t nameSiClassInfo =
        writer.cstring("N10__cxxabiv120__si_class_type_infoE");
    const uint64_t nameVmiClassInfo =
        writer.cstring("N10__cxxabiv121__vmi_class_type_infoE");
    const uint64_t logicErrorFallback = writer.cstring("std::logic_error");

    // std::type_info has one virtual (the destructor).
    const uint64_t tvTypeInfo = writer.allocate(4 * sizeof(uint64_t));
    // __shim_type_info inherits type_info and adds noop1, noop2 and
    // can_catch; __class_type_info then adds the three search virtuals.
    const uint64_t tvClassInfo = writer.allocate(10 * sizeof(uint64_t));
    const uint64_t tvSiClassInfo = writer.allocate(10 * sizeof(uint64_t));
    const uint64_t tvVmiClassInfo = writer.allocate(10 * sizeof(uint64_t));
    // std::exception has the destructor and what().
    const uint64_t tvException = writer.allocate(5 * sizeof(uint64_t));
    const uint64_t tvBadAlloc = writer.allocate(5 * sizeof(uint64_t));
    const uint64_t tvBadArray = writer.allocate(5 * sizeof(uint64_t));
    const uint64_t tvLogicError = writer.allocate(5 * sizeof(uint64_t));
    const uint64_t tvLengthError = writer.allocate(5 * sizeof(uint64_t));

    const uint64_t tiTypeInfo = writer.allocate(16);
    const uint64_t tiClassInfo = writer.allocate(16);
    const uint64_t tiSiClassInfo = writer.allocate(16);
    const uint64_t tiVmiClassInfo = writer.allocate(16);
    const uint64_t tiException = writer.allocate(16);
    const uint64_t tiBadAlloc = writer.allocate(16);
    const uint64_t tiBadArray = writer.allocate(16);
    const uint64_t tiLogicError = writer.allocate(16);
    const uint64_t tiLengthError = writer.allocate(16);
    const uint64_t tiSharedWeak = writer.allocate(16);

    if (nameTypeInfo == 0 || nameException == 0 || nameBadAlloc == 0 ||
        nameBadArray == 0 || nameLogicError == 0 || nameLengthError == 0 ||
        nameSharedWeak == 0 || nameClassInfo == 0 || nameSiClassInfo == 0 ||
        nameVmiClassInfo == 0 || tvTypeInfo == 0 || tvClassInfo == 0 ||
        tvSiClassInfo == 0 || tvVmiClassInfo == 0 || tvException == 0 ||
        tvBadAlloc == 0 || tvBadArray == 0 || tvLogicError == 0 ||
        tvLengthError == 0 || tiTypeInfo == 0 || tiClassInfo == 0 ||
        tiSiClassInfo == 0 || tiVmiClassInfo == 0 || tiException == 0 ||
        tiBadAlloc == 0 || tiBadArray == 0 || tiLogicError == 0 ||
        tiLengthError == 0 || tiSharedWeak == 0) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "libc++abi RTTI block is too small");
    }

    const auto setTypeInfo = [&writer](uint64_t typeInfo, uint64_t vtable,
                                       uint64_t name) {
        writer.word(typeInfo, vtable + 16U);
        writer.word(typeInfo + 8U, name);
    };
    const auto setVtableTypeInfo = [&writer](uint64_t vtable,
                                             uint64_t typeInfo) {
        writer.word(vtable, 0);
        writer.word(vtable + 8U, typeInfo);
    };
    const auto setSlot = [&writer](uint64_t vtable, size_t index,
                                   uint64_t function) {
        writer.word(vtable + index * sizeof(uint64_t), function);
    };

    core::Status failure = core::Status::ok();
    const auto bindCall = [&](std::string_view identity,
                              exec::AArch64TypedHostCallHandler handler)
        -> uint64_t {
        if (!failure) return 0;
        uint64_t address = 0;
        const auto status = bridge.bind(
            identity, exec::darwinBridgeABIForSymbol(identity),
            std::move(handler), address);
        if (!status) {
            failure = status;
            return 0;
        }
        return address;
    };

    const uint64_t noop = bindCall("libc++abi.__abi_noop", [](auto&) {
        return core::Status::ok();
    });
    const uint64_t canCatch = bindCall(
        "libc++abi.__abi_type_info_can_catch", [](auto& frame) {
            // Without a guest re-entry API only exact type_info identity can
            // be decided here; derived-to-base catches fall through to the
            // personality routine, which Mosaic does not implement yet.
            frame.generalPurpose[0] =
                frame.generalPurpose[1] == frame.generalPurpose[0] ? 1 : 0;
            return core::Status::ok();
        });
    const uint64_t whatException = bindCall(
        "libc++abi.__abi_what_exception",
        [address = writer.cstring("std::exception")](auto& frame) {
            frame.generalPurpose[0] = address;
            return core::Status::ok();
        });
    const uint64_t whatBadAlloc = bindCall(
        "libc++abi.__abi_what_bad_alloc",
        [address = writer.cstring("std::bad_alloc")](auto& frame) {
            frame.generalPurpose[0] = address;
            return core::Status::ok();
        });
    const uint64_t whatBadArray = bindCall(
        "libc++abi.__abi_what_bad_array_new_length",
        [address = writer.cstring("bad_array_new_length")](auto& frame) {
            frame.generalPurpose[0] = address;
            return core::Status::ok();
        });
    const uint64_t whatLogicError = bindCall(
        "libc++abi.__abi_what_logic_error",
        [fallback = logicErrorFallback](auto& frame) {
            // std::logic_error stores std::__libcpp_refstring, which libc++abi
            // documents as one pointer; it is the C string returned by what().
            uint64_t message = 0;
            if (const auto* words = reinterpret_cast<const uint64_t*>(
                    readableGuestBytes(frame, frame.generalPurpose[0], 16));
                words != nullptr) {
                message = words[1];
            }
            frame.generalPurpose[0] = message != 0 ? message : fallback;
            return core::Status::ok();
        });
    if (!failure) return failure;
    if (noop == 0 || canCatch == 0 || whatException == 0 ||
        whatBadAlloc == 0 || whatBadArray == 0 || whatLogicError == 0) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "libc++abi RTTI trampoline binding failed");
    }

    // type_info objects.
    setTypeInfo(tiTypeInfo, tvTypeInfo, nameTypeInfo);
    setTypeInfo(tiClassInfo, tvClassInfo, nameClassInfo);
    setTypeInfo(tiSiClassInfo, tvSiClassInfo, nameSiClassInfo);
    setTypeInfo(tiVmiClassInfo, tvVmiClassInfo, nameVmiClassInfo);
    setTypeInfo(tiException, tvException, nameException);
    setTypeInfo(tiBadAlloc, tvBadAlloc, nameBadAlloc);
    setTypeInfo(tiBadArray, tvBadArray, nameBadArray);
    setTypeInfo(tiLogicError, tvLogicError, nameLogicError);
    setTypeInfo(tiLengthError, tvLengthError, nameLengthError);
    setTypeInfo(tiSharedWeak, tvTypeInfo, nameSharedWeak);

    setVtableTypeInfo(tvTypeInfo, tiTypeInfo);
    setVtableTypeInfo(tvClassInfo, tiClassInfo);
    setVtableTypeInfo(tvSiClassInfo, tiSiClassInfo);
    setVtableTypeInfo(tvVmiClassInfo, tiVmiClassInfo);
    setVtableTypeInfo(tvException, tiException);
    setVtableTypeInfo(tvBadAlloc, tiBadAlloc);
    setVtableTypeInfo(tvBadArray, tiBadArray);
    setVtableTypeInfo(tvLogicError, tiLogicError);
    setVtableTypeInfo(tvLengthError, tiLengthError);

    for (const uint64_t vtable :
         {tvTypeInfo, tvClassInfo, tvSiClassInfo, tvVmiClassInfo,
          tvException, tvBadAlloc, tvBadArray, tvLogicError, tvLengthError}) {
        setSlot(vtable, 2, noop);
        setSlot(vtable, 3, noop);
    }
    for (const uint64_t vtable : {tvClassInfo, tvSiClassInfo, tvVmiClassInfo}) {
        setSlot(vtable, 4, noop);       // __shim_type_info::noop1
        setSlot(vtable, 5, noop);       // __shim_type_info::noop2
        setSlot(vtable, 6, canCatch);   // can_catch
        setSlot(vtable, 7, noop);       // search_above_dst
        setSlot(vtable, 8, noop);       // search_below_dst
        setSlot(vtable, 9, noop);       // has_unambiguous_public_base
    }
    setSlot(tvException, 4, whatException);
    setSlot(tvBadAlloc, 4, whatBadAlloc);
    setSlot(tvBadArray, 4, whatBadArray);
    setSlot(tvLogicError, 4, whatLogicError);
    setSlot(tvLengthError, 4, whatLogicError);

    abi.symbols.emplace("_ZTVSt9type_info", tvTypeInfo);
    abi.symbols.emplace("_ZTISt9type_info", tiTypeInfo);
    abi.symbols.emplace("_ZTVN10__cxxabiv117__class_type_infoE", tvClassInfo);
    abi.symbols.emplace("_ZTIN10__cxxabiv117__class_type_infoE", tiClassInfo);
    abi.symbols.emplace("_ZTVN10__cxxabiv120__si_class_type_infoE",
                        tvSiClassInfo);
    abi.symbols.emplace("_ZTIN10__cxxabiv120__si_class_type_infoE",
                        tiSiClassInfo);
    abi.symbols.emplace("_ZTVN10__cxxabiv121__vmi_class_type_infoE",
                        tvVmiClassInfo);
    abi.symbols.emplace("_ZTIN10__cxxabiv121__vmi_class_type_infoE",
                        tiVmiClassInfo);
    abi.symbols.emplace("_ZTVSt9exception", tvException);
    abi.symbols.emplace("_ZTISt9exception", tiException);
    abi.symbols.emplace("_ZTVSt9bad_alloc", tvBadAlloc);
    abi.symbols.emplace("_ZTISt9bad_alloc", tiBadAlloc);
    abi.symbols.emplace("_ZTVSt20bad_array_new_length", tvBadArray);
    abi.symbols.emplace("_ZTISt20bad_array_new_length", tiBadArray);
    abi.symbols.emplace("_ZTVSt11logic_error", tvLogicError);
    abi.symbols.emplace("_ZTISt11logic_error", tiLogicError);
    abi.symbols.emplace("_ZTVSt12length_error", tvLengthError);
    abi.symbols.emplace("_ZTISt12length_error", tiLengthError);
    abi.symbols.emplace("_ZTINSt3__119__shared_weak_countE", tiSharedWeak);

    // Keep the block identity for diagnostics; the heap region itself is
    // already published by win32LibSystemProviderData.
    abi.address = blockAddress;
    abi.size = writer.used;
    abi.ready = true;
    return core::Status::ok();
}

core::Status ensureWin32LibCxxAbiData(
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    exec::AArch64HostCallBridge& bridge) {
    auto& abi = win32LibCxxAbiState(state);
    std::lock_guard lock(abi.mutex);
    return buildWin32LibCxxAbiDataLocked(state, bridge, abi);
}


core::Status writeStringResult(exec::AArch64GuestServiceCallFrame& frame,
                               const Heap& heap, std::string_view text) {
    const uint64_t destination = frame.indirectResult;
    uint64_t* words = writableStringObject(frame, destination);
    if (words == nullptr) {
        return core::Status::error(
            core::StatusCode::InvalidFormat,
            "libc++ by-value string destination is outside writable guest memory");
    }
    // The hidden return slot holds an unconstructed object.
    std::memset(words, 0, kStringBytes);
    auto status = writeStringObject(heap, words, text);
    if (status) frame.generalPurpose[0] = destination;
    return status;
}

// Mutating members share the pattern: read the receiver's current content,
// apply the operation, write the result back and return `this`.
template <typename Operation>
core::Status bindStringMutation(std::string_view identity,
                                exec::AArch64HostCallBridge& bridge,
                                const Heap& heap, Operation operation,
                                uint64_t& guestAddress) {
    return bindWin32ProviderCall(
        "libc++", identity, bridge,
        [heap, operation = std::move(operation)](auto& frame) {
            uint64_t* words = writableStringObject(frame, frame.generalPurpose[0]);
            if (words == nullptr) {
                return core::Status::error(
                    core::StatusCode::InvalidArgument,
                    "libc++ string receiver is outside writable guest memory");
            }
            std::string text;
            if (!readGuestStringObject(words, text)) {
                return core::Status::error(
                    core::StatusCode::InvalidArgument,
                    "libc++ string receiver has an invalid size");
            }
            auto status = operation(frame, text);
            if (!status) return status;
            status = writeStringObject(heap, words, text);
            if (status) frame.generalPurpose[0] = reinterpret_cast<uint64_t>(words);
            return status;
        },
        guestAddress);
}

uint64_t multiplyModulo(uint64_t left, uint64_t right, uint64_t modulus) {
    unsigned __int64 high = 0;
    const unsigned __int64 low = _umul128(left, right, &high);
    unsigned __int64 remainder = 0;
    (void)_udiv128(high, low, modulus, &remainder);
    return remainder;
}

uint64_t powerModulo(uint64_t base, uint64_t exponent, uint64_t modulus) {
    uint64_t result = 1;
    base %= modulus;
    while (exponent != 0) {
        if ((exponent & 1U) != 0) result = multiplyModulo(result, base, modulus);
        base = multiplyModulo(base, base, modulus);
        exponent >>= 1;
    }
    return result;
}

bool isPrime(uint64_t value) {
    if (value < 2) return false;
    static constexpr uint64_t kBases[] = {2,     325,     9375,   28178,
                                          450775, 9780504, 1795265022};
    for (const uint64_t prime : {2ULL, 3ULL, 5ULL, 7ULL, 11ULL, 13ULL,
                                 17ULL, 19ULL, 23ULL, 29ULL, 31ULL, 37ULL}) {
        if (value == prime) return true;
        if (value % prime == 0) return false;
    }
    uint64_t odd = value - 1;
    unsigned shifts = 0;
    while ((odd & 1U) == 0) {
        odd >>= 1;
        ++shifts;
    }
    for (const uint64_t base : kBases) {
        uint64_t candidate = base % value;
        if (candidate == 0) continue;
        uint64_t witness = powerModulo(candidate, odd, value);
        if (witness == 1 || witness == value - 1) continue;
        bool composite = true;
        for (unsigned round = 1; round < shifts; ++round) {
            witness = multiplyModulo(witness, witness, value);
            if (witness == value - 1) {
                composite = false;
                break;
            }
        }
        if (composite) return false;
    }
    return true;
}

uint64_t nextPrime(uint64_t value) {
    if (value <= 2) return 2;
    uint64_t candidate = value | 1U;
    while (!isPrime(candidate)) {
        if (candidate > UINT64_MAX - 2U) return candidate;
        candidate += 2U;
    }
    return candidate;
}

}  // namespace

bool isWin32LibCxxInstallName(std::string_view installName) noexcept {
    const auto slash = installName.find_last_of("/\\");
    const auto base = slash == std::string_view::npos
        ? installName : installName.substr(slash + 1);
    return base == "libc++.1.dylib" || base == "libc++.dylib" ||
           base == "libc++abi.dylib" || base == "libc++abi.1.dylib";
}

core::Status bindWin32LibCxxProviderSymbol(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t& guestAddress,
    bool& handled) {
    handled = false;
    const Heap heap{state};
    const auto symbol = bareSymbol(symbolName);

    // RTTI objects and vtables are data, not calls. They live in one
    // guest-resident block built on first use.
    {
        auto& abi = win32LibCxxAbiState(state);
        std::lock_guard lock(abi.mutex);
        if (!abi.ready) {
            const auto abiStatus =
                buildWin32LibCxxAbiDataLocked(state, bridge, abi);
            if (!abiStatus) return abiStatus;
        }
        if (const auto found = abi.symbols.find(std::string(symbol));
            found != abi.symbols.end()) {
            handled = true;
            guestAddress = found->second;
            return core::Status::ok();
        }
    }

    // Itanium operator new/delete. libc++'s std::string and containers route
    // their storage through these, so they must share the guest heap instead
    // of the host CRT heap.
    if (symbol == "_Znwm" || symbol == "_Znam" ||
        symbol == "_ZnwmSt11align_val_t" ||
        symbol == "_ZnamSt11align_val_t") {
        const bool aligned = symbol.ends_with("St11align_val_t");
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [heap, aligned](auto& frame) {
                const size_t size = static_cast<size_t>(frame.generalPurpose[0]);
                size_t alignment = kNewAlignment;
                if (aligned) {
                    alignment = static_cast<size_t>(frame.generalPurpose[1]);
                    if (alignment == 0 ||
                        (alignment & (alignment - 1U)) != 0) {
                        return core::Status::error(
                            core::StatusCode::InvalidArgument,
                            "libc++ operator new received a non-power-of-two alignment");
                    }
                }
                frame.generalPurpose[0] = heap.allocate(size, alignment);
                if (frame.generalPurpose[0] == 0) {
                    return core::Status::error(
                        core::StatusCode::ResourceExhausted,
                        "libc++ operator new exhausted the guest heap");
                }
                return core::Status::ok();
            },
            guestAddress);
    }
    if (symbol == "_ZdlPvm" || symbol == "_ZdlPvmSt11align_val_t" ||
        symbol == "_ZdaPvm" || symbol == "_ZdaPvmSt11align_val_t" ||
        symbol == "_ZdlPv" || symbol == "_ZdaPv") {
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [heap](auto& frame) {
                heap.release(frame.generalPurpose[0]);
                return core::Status::ok();
            },
            guestAddress);
    }

    if (symbol == "_ZNSt3__112__next_primeEm") {
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = nextPrime(frame.generalPurpose[0]);
                return core::Status::ok();
            },
            guestAddress);
    }
    if (symbol == "_ZNSt3__16thread20hardware_concurrencyEv") {
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] =
                    GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
                return core::Status::ok();
            },
            guestAddress);
    }

    if (symbol == "_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6appendEPKc") {
        handled = true;
        return bindStringMutation(
            symbolName, bridge, heap,
            [](auto& frame, std::string& text) {
                std::string input;
                if (!readGuestCString(frame, frame.generalPurpose[1], input)) {
                    return core::Status::error(
                        core::StatusCode::InvalidFormat,
                        "libc++ string append source is outside readable guest memory");
                }
                text += input;
                return core::Status::ok();
            },
            guestAddress);
    }
    if (symbol == "_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6appendEPKcm") {
        handled = true;
        return bindStringMutation(
            symbolName, bridge, heap,
            [](auto& frame, std::string& text) {
                std::string input;
                if (!readGuestBytesString(frame, frame.generalPurpose[1],
                                          static_cast<size_t>(frame.generalPurpose[2]),
                                          input)) {
                    return core::Status::error(
                        core::StatusCode::InvalidFormat,
                        "libc++ string append source is outside readable guest memory");
                }
                text += input;
                return core::Status::ok();
            },
            guestAddress);
    }
    if (symbol == "_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6appendEmc") {
        handled = true;
        return bindStringMutation(
            symbolName, bridge, heap,
            [](auto& frame, std::string& text) {
                const size_t count = static_cast<size_t>(frame.generalPurpose[1]);
                if (count > kMaximumGuestString) {
                    return core::Status::error(core::StatusCode::InvalidArgument,
                                               "libc++ string append count is too large");
                }
                text.append(count, static_cast<char>(frame.generalPurpose[2] & 0xffU));
                return core::Status::ok();
            },
            guestAddress);
    }
    if (symbol == "_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6assignEPKc") {
        handled = true;
        return bindStringMutation(
            symbolName, bridge, heap,
            [](auto& frame, std::string& text) {
                std::string input;
                if (!readGuestCString(frame, frame.generalPurpose[1], input)) {
                    return core::Status::error(
                        core::StatusCode::InvalidFormat,
                        "libc++ string assign source is outside readable guest memory");
                }
                text = std::move(input);
                return core::Status::ok();
            },
            guestAddress);
    }
    if (symbol == "_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6insertEmPKc") {
        handled = true;
        return bindStringMutation(
            symbolName, bridge, heap,
            [](auto& frame, std::string& text) {
                const size_t position = static_cast<size_t>(frame.generalPurpose[1]);
                std::string input;
                if (position > text.size() ||
                    !readGuestCString(frame, frame.generalPurpose[2], input)) {
                    return core::Status::error(
                        core::StatusCode::InvalidArgument,
                        "libc++ string insert position or source is invalid");
                }
                text.insert(position, input);
                return core::Status::ok();
            },
            guestAddress);
    }
    if (symbol == "_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6insertEmPKcm") {
        handled = true;
        return bindStringMutation(
            symbolName, bridge, heap,
            [](auto& frame, std::string& text) {
                const size_t position = static_cast<size_t>(frame.generalPurpose[1]);
                std::string input;
                if (position > text.size() ||
                    !readGuestBytesString(frame, frame.generalPurpose[2],
                                          static_cast<size_t>(frame.generalPurpose[3]),
                                          input)) {
                    return core::Status::error(
                        core::StatusCode::InvalidArgument,
                        "libc++ string insert position or source is invalid");
                }
                text.insert(position, input);
                return core::Status::ok();
            },
            guestAddress);
    }
    if (symbol == "_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE5eraseEmm") {
        handled = true;
        return bindStringMutation(
            symbolName, bridge, heap,
            [](auto& frame, std::string& text) {
                const size_t position = static_cast<size_t>(frame.generalPurpose[1]);
                const size_t count = static_cast<size_t>(frame.generalPurpose[2]);
                if (position > text.size()) {
                    return core::Status::error(
                        core::StatusCode::InvalidArgument,
                        "libc++ string erase position is out of range");
                }
                text.erase(position, count);
                return core::Status::ok();
            },
            guestAddress);
    }
    if (symbol == "_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6resizeEmc") {
        handled = true;
        return bindStringMutation(
            symbolName, bridge, heap,
            [](auto& frame, std::string& text) {
                const size_t size = static_cast<size_t>(frame.generalPurpose[1]);
                const char fill = static_cast<char>(frame.generalPurpose[2] & 0xffU);
                if (size > kMaximumGuestString) {
                    return core::Status::error(core::StatusCode::InvalidArgument,
                                               "libc++ string resize is too large");
                }
                text.resize(size, fill);
                return core::Status::ok();
            },
            guestAddress);
    }
    if (symbol == "_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE9push_backEc") {
        handled = true;
        return bindStringMutation(
            symbolName, bridge, heap,
            [](auto& frame, std::string& text) {
                text.push_back(static_cast<char>(frame.generalPurpose[1] & 0xffU));
                return core::Status::ok();
            },
            guestAddress);
    }
    if (symbol == "_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEEaSERKS5_") {
        handled = true;
        return bindStringMutation(
            symbolName, bridge, heap,
            [](auto& frame, std::string& text) {
                const uint64_t* source =
                    readableStringObject(frame, frame.generalPurpose[1]);
                if (source == nullptr || !readGuestStringObject(source, text)) {
                    return core::Status::error(
                        core::StatusCode::InvalidArgument,
                        "libc++ string assignment source is invalid");
                }
                return core::Status::ok();
            },
            guestAddress);
    }
    if (symbol == "_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE7reserveEm") {
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [heap](auto& frame) {
                uint64_t* words = writableStringObject(frame, frame.generalPurpose[0]);
                if (words == nullptr) {
                    return core::Status::error(
                        core::StatusCode::InvalidArgument,
                        "libc++ string receiver is outside writable guest memory");
                }
                const size_t requested = static_cast<size_t>(frame.generalPurpose[1]);
                if (requested > kMaximumGuestString) {
                    return core::Status::error(core::StatusCode::InvalidArgument,
                                               "libc++ string reserve size is too large");
                }
                auto status = ensureStringCapacity(heap, words, requested);
                if (status) frame.generalPurpose[0] = reinterpret_cast<uint64_t>(words);
                return status;
            },
            guestAddress);
    }

    if (symbol == "_ZNSt3__19to_stringEi" ||
        symbol == "_ZNSt3__19to_stringEj" ||
        symbol == "_ZNSt3__19to_stringEl" ||
        symbol == "_ZNSt3__19to_stringEm" ||
        symbol == "_ZNSt3__19to_stringEx" ||
        symbol == "_ZNSt3__19to_stringEy") {
        handled = true;
        const bool unsignedValue = symbol.back() == 'j' || symbol.back() == 'y';
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [heap, unsignedValue](auto& frame) {
                char buffer[32] = {};
                if (unsignedValue) {
                    std::snprintf(buffer, sizeof(buffer), "%llu",
                                  static_cast<unsigned long long>(
                                      frame.generalPurpose[0]));
                } else {
                    std::snprintf(buffer, sizeof(buffer), "%lld",
                                  static_cast<long long>(
                                      static_cast<int64_t>(frame.generalPurpose[0])));
                }
                return writeStringResult(frame, heap, buffer);
            },
            guestAddress);
    }
    if (symbol ==
        "_ZNSt3__1plIcNS_11char_traitsIcEENS_9allocatorIcEEEENS_12basic_stringIT_T0_T1_EEPKS6_RKS9_") {
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [heap](auto& frame) {
                std::string left;
                if (!readGuestCString(frame, frame.generalPurpose[0], left)) {
                    return core::Status::error(
                        core::StatusCode::InvalidFormat,
                        "libc++ string concatenation left operand is unreadable");
                }
                const uint64_t* right =
                    readableStringObject(frame, frame.generalPurpose[1]);
                std::string rightText;
                if (right == nullptr || !readGuestStringObject(right, rightText)) {
                    return core::Status::error(
                        core::StatusCode::InvalidFormat,
                        "libc++ string concatenation right operand is invalid");
                }
                left += rightText;
                return writeStringResult(frame, heap, left);
            },
            guestAddress);
    }

    // std::__1::__shared_weak_count control-block lifecycle. The guest's
    // derived control block owns __on_zero_shared_weak(); Mosaic cannot
    // re-enter guest virtuals from a provider yet, so the control block is
    // retained when the last weak owner disappears (a bounded leak during
    // teardown) instead of risking a use-after-free.
    if (symbol ==
        "_ZNSt3__119__shared_weak_count14__release_weakEv") {
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [](auto& frame) {
                auto* words = reinterpret_cast<uint64_t*>(
                    writableGuestBytes(frame, frame.generalPurpose[0], 24));
                if (words == nullptr) {
                    return core::Status::error(
                        core::StatusCode::InvalidArgument,
                        "libc++ shared_weak_count is outside writable guest memory");
                }
                if (words[2] > 0) --words[2];
                return core::Status::ok();
            },
            guestAddress);
    }
    if (symbol == "_ZNSt3__119__shared_weak_countD2Ev") {
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [](auto&) { return core::Status::ok(); }, guestAddress);
    }
    if (symbol ==
        "_ZNKSt3__119__shared_weak_count13__get_deleterERKSt9type_info") {
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            },
            guestAddress);
    }

    // std::exception hierarchy. Only the members that Xcode's frameworks
    // import are provided; they are the out-of-line parts libc++abi normally
    // implements. The what() strings are host literals, matching libc++abi.
    if (symbol == "_ZNSt9exceptionD2Ev" ||
        symbol == "_ZNSt9exceptionD1Ev" ||
        symbol == "_ZNSt9exceptionD0Ev") {
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [](auto&) { return core::Status::ok(); }, guestAddress);
    }
    if (symbol == "_ZNKSt9exception4whatEv") {
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] =
                    reinterpret_cast<uint64_t>("std::exception");
                return core::Status::ok();
            },
            guestAddress);
    }
    if (symbol == "_ZNSt11logic_errorC2EPKc") {
        auto& abi = win32LibCxxAbiState(state);
        uint64_t vtable = 0;
        {
            std::lock_guard lock(abi.mutex);
            if (const auto found = abi.symbols.find("_ZTVSt11logic_error");
                found != abi.symbols.end()) {
                vtable = found->second;
            }
        }
        if (vtable == 0) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "libc++abi logic_error vtable is missing");
        }
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [heap, vtable](auto& frame) {
                auto* words = reinterpret_cast<uint64_t*>(
                    writableGuestBytes(frame, frame.generalPurpose[0], 16));
                if (words == nullptr) {
                    return core::Status::error(
                        core::StatusCode::InvalidArgument,
                        "libc++ logic_error is outside writable guest memory");
                }
                std::string message;
                if (frame.generalPurpose[1] != 0) {
                    (void)readGuestCString(frame, frame.generalPurpose[1],
                                           message);
                }
                const uint64_t copy = heap.allocate(message.size() + 1U);
                if (copy == 0) {
                    return core::Status::error(
                        core::StatusCode::ResourceExhausted,
                        "libc++ logic_error message allocation failed");
                }
                std::memcpy(reinterpret_cast<void*>(copy), message.data(),
                            message.size());
                reinterpret_cast<uint8_t*>(copy)[message.size()] = 0;
                words[0] = vtable + 16U;
                words[1] = copy;
                return core::Status::ok();
            },
            guestAddress);
    }
    if (symbol == "_ZNSt12length_errorD1Ev" ||
        symbol == "_ZNSt12length_errorD2Ev") {
        // The message copy allocated by logic_error's constructor is kept
        // (bounded leak) because libc++'s refstring is normally shared by
        // copies; freeing here could double-free a copied exception.
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [](auto&) { return core::Status::ok(); }, guestAddress);
    }
    if (symbol == "_ZNSt20bad_array_new_lengthC1Ev" ||
        symbol == "_ZNSt20bad_array_new_lengthC2Ev") {
        auto& abi = win32LibCxxAbiState(state);
        uint64_t vtable = 0;
        {
            std::lock_guard lock(abi.mutex);
            if (const auto found =
                    abi.symbols.find("_ZTVSt20bad_array_new_length");
                found != abi.symbols.end()) {
                vtable = found->second;
            }
        }
        if (vtable == 0) {
            return core::Status::error(
                core::StatusCode::InternalError,
                "libc++abi bad_array_new_length vtable is missing");
        }
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [vtable](auto& frame) {
                auto* words = reinterpret_cast<uint64_t*>(
                    writableGuestBytes(frame, frame.generalPurpose[0], 8));
                if (words == nullptr) {
                    return core::Status::error(
                        core::StatusCode::InvalidArgument,
                        "libc++ bad_array_new_length is outside writable guest memory");
                }
                words[0] = vtable + 16U;
                return core::Status::ok();
            },
            guestAddress);
    }
    if (symbol == "_ZNSt20bad_array_new_lengthD1Ev" ||
        symbol == "_ZNSt20bad_array_new_lengthD2Ev") {
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [](auto&) { return core::Status::ok(); }, guestAddress);
    }

    // std::terminate and the C++ ABI entry points that can only run during
    // unwinding. Mosaic's ARM64 DBT has no Darwin C++ unwinder yet, so these
    // fail closed with the thrown type instead of corrupting the stack.
    if (symbol == "_ZSt9terminatev") {
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [](auto&) {
                core::logMessage(core::LogLevel::Critical, "libc++abi",
                                 "guest called std::terminate");
                return core::Status::error(core::StatusCode::Unsupported,
                                           "std::terminate called by guest");
            },
            guestAddress);
    }
    const auto bindThrow = [&](std::string_view identity,
                               std::string_view message) -> core::Status {
        handled = true;
        return bindWin32ProviderCall(
            "libc++", identity, bridge,
            [message](auto& frame) {
                std::string typeName;
                const uint64_t typeInfo = frame.generalPurpose[1];
                if (typeInfo != 0) {
                    uint64_t name = 0;
                    if (const auto* bytes = readableGuestBytes(
                            frame, typeInfo + 8U, sizeof(name));
                        bytes != nullptr) {
                        std::memcpy(&name, bytes, sizeof(name));
                        name &= ~(1ULL << 63);
                        (void)readGuestCString(frame, name, typeName);
                    }
                }
                core::logMessage(
                    core::LogLevel::Critical, "libc++abi",
                    std::string(message) +
                        (typeName.empty() ? std::string() : " (type " + typeName + ")"));
                return core::Status::error(
                    core::StatusCode::Unsupported,
                    std::string(message));
            },
            guestAddress);
    };
    if (symbol == "__cxa_throw") {
        return bindThrow(symbolName,
                         "guest threw a C++ exception; ARM64 DBT has no C++ unwinder");
    }
    if (symbol == "__cxa_rethrow") {
        return bindThrow(symbolName,
                         "guest rethrew a C++ exception; ARM64 DBT has no C++ unwinder");
    }
    if (symbol == "__cxa_allocate_exception") {
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [heap](auto& frame) {
                const size_t size = static_cast<size_t>(frame.generalPurpose[0]);
                if (size > kMaximumGuestString) {
                    return core::Status::error(
                        core::StatusCode::InvalidArgument,
                        "libc++ exception object is unreasonably large");
                }
                frame.generalPurpose[0] = heap.allocate(size == 0 ? 1 : size);
                if (frame.generalPurpose[0] == 0) {
                    return core::Status::error(
                        core::StatusCode::ResourceExhausted,
                        "libc++ exception allocation exhausted the guest heap");
                }
                return core::Status::ok();
            },
            guestAddress);
    }
    if (symbol == "__cxa_free_exception") {
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [heap](auto& frame) {
                heap.release(frame.generalPurpose[0]);
                return core::Status::ok();
            },
            guestAddress);
    }
    if (symbol == "__cxa_begin_catch" ||
        symbol == "__cxa_get_exception_ptr") {
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = frame.generalPurpose[0];
                return core::Status::ok();
            },
            guestAddress);
    }
    if (symbol == "__cxa_end_catch") {
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [](auto&) { return core::Status::ok(); }, guestAddress);
    }
    if (symbol == "__cxa_current_exception_type") {
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            },
            guestAddress);
    }
    if (symbol == "__cxa_bad_cast" || symbol == "__cxa_bad_typeid" ||
        symbol == "__cxa_throw_bad_array_new_length" ||
        symbol == "__cxa_call_unexpected" ||
        symbol == "__cxa_call_terminate" ||
        symbol == "__cxa_deleted_virtual") {
        handled = true;
        const std::string identityText(symbol);
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [identityText](auto&) {
                core::logMessage(core::LogLevel::Critical, "libc++abi",
                                 identityText + " reached the guest");
                return core::Status::error(
                    core::StatusCode::Unsupported,
                    identityText + " is not supported by ARM64 DBT");
            },
            guestAddress);
    }

    // C++ ABI runtime surface.
    if (symbol == "__cxa_guard_acquire") {
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [](auto& frame) {
                auto* guard = writableGuestBytes(frame, frame.generalPurpose[0],
                                                sizeof(uint64_t));
                if (guard == nullptr) {
                    return core::Status::error(
                        core::StatusCode::InvalidArgument,
                        "libc++ guard variable is outside writable guest memory");
                }
                uint64_t value = 0;
                std::memcpy(&value, guard, sizeof(value));
                if ((value & 1U) != 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                value |= 1U;
                std::memcpy(guard, &value, sizeof(value));
                frame.generalPurpose[0] = 1;
                return core::Status::ok();
            },
            guestAddress);
    }
    if (symbol == "__cxa_guard_release" || symbol == "__cxa_guard_abort") {
        handled = true;
        const bool release = symbol == "__cxa_guard_release";
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [release](auto& frame) {
                auto* guard = writableGuestBytes(frame, frame.generalPurpose[0],
                                                sizeof(uint64_t));
                if (guard == nullptr) {
                    return core::Status::error(
                        core::StatusCode::InvalidArgument,
                        "libc++ guard variable is outside writable guest memory");
                }
                uint64_t value = 0;
                std::memcpy(&value, guard, sizeof(value));
                value = release ? (value | 1U) : (value & ~1U);
                std::memcpy(guard, &value, sizeof(value));
                return core::Status::ok();
            },
            guestAddress);
    }
    if (symbol == "__cxa_pure_virtual") {
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [](auto&) {
                core::logMessage(core::LogLevel::Critical, "libc++",
                                 "guest called a pure virtual function");
                return core::Status::error(core::StatusCode::Unsupported,
                                           "libc++ pure virtual call");
            },
            guestAddress);
    }
    if (symbol == "__cxa_demangle") {
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [](auto& frame) {
                // libc++abi's demangler is not available on Windows and the
                // Swift runtime treats a null result as "keep the raw name".
                const uint64_t statusAddress = frame.generalPurpose[3];
                if (statusAddress != 0) {
                    auto* slot = writableGuestBytes(frame, statusAddress, sizeof(int));
                    if (slot != nullptr) {
                        const int invalid = -1;
                        std::memcpy(slot, &invalid, sizeof(invalid));
                    }
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            },
            guestAddress);
    }
    if (symbol == "__gxx_personality_v0") {
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [](auto& frame) {
                // No Darwin C++ unwinder is available yet. Report "continue
                // unwinding" so frames are skipped instead of mis-handled.
                frame.generalPurpose[0] = kContinueUnwind;
                return core::Status::ok();
            },
            guestAddress);
    }

    if (symbol == "_ZNSt3__15mutex4lockEv") {
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [](auto& frame) {
                const auto mutex = libCxxMutexFor(frame.generalPurpose[0], true);
                if (!mutex) {
                    return core::Status::error(
                        core::StatusCode::InvalidArgument,
                        "libc++ mutex object address is null");
                }
                try {
                    mutex->lock();
                } catch (const std::system_error& error) {
                    return core::Status::error(core::StatusCode::InternalError,
                                               "libc++ mutex lock failed: " +
                                                   std::string(error.what()));
                }
                return core::Status::ok();
            },
            guestAddress);
    }
    if (symbol == "_ZNSt3__15mutex6unlockEv") {
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [](auto& frame) {
                const auto mutex = libCxxMutexFor(frame.generalPurpose[0], false);
                if (mutex) mutex->unlock();
                return core::Status::ok();
            },
            guestAddress);
    }
    if (symbol == "_ZNSt3__15mutexD1Ev") {
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [](auto& frame) {
                auto& sync = libCxxSyncState();
                std::lock_guard lock(sync.mutex);
                sync.mutexes.erase(frame.generalPurpose[0]);
                return core::Status::ok();
            },
            guestAddress);
    }
    if (symbol == "_ZNSt3__118condition_variableD1Ev") {
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [](auto& frame) {
                auto& sync = libCxxSyncState();
                std::lock_guard lock(sync.mutex);
                sync.conditions.erase(frame.generalPurpose[0]);
                return core::Status::ok();
            },
            guestAddress);
    }
    if (symbol == "_ZNSt3__118condition_variable10notify_allEv") {
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [](auto& frame) {
                const auto condition =
                    libCxxConditionFor(frame.generalPurpose[0], false);
                if (condition) condition->condition.notify_all();
                return core::Status::ok();
            },
            guestAddress);
    }
    if (symbol ==
        "_ZNSt3__118condition_variable4waitERNS_11unique_lockINS_5mutexEEE") {
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [](auto& frame) {
                const uint64_t conditionAddress = frame.generalPurpose[0];
                const uint64_t lockAddress = frame.generalPurpose[1];
                if (lockAddress == 0) {
                    return core::Status::error(
                        core::StatusCode::InvalidArgument,
                        "libc++ condition_variable wait lock is null");
                }
                const auto lockBytes =
                    readableGuestBytes(frame, lockAddress, sizeof(uint64_t));
                if (lockBytes == nullptr) {
                    return core::Status::error(
                        core::StatusCode::InvalidFormat,
                        "libc++ unique_lock is outside readable guest memory");
                }
                uint64_t mutexAddress = 0;
                std::memcpy(&mutexAddress, lockBytes, sizeof(mutexAddress));
                const auto mutex = libCxxMutexFor(mutexAddress, false);
                const auto condition = libCxxConditionFor(conditionAddress, true);
                if (!mutex || !condition) {
                    return core::Status::error(
                        core::StatusCode::InvalidArgument,
                        "libc++ condition_variable wait has no locked mutex");
                }
                try {
                    // The guest unique_lock owns the mutex before wait(); hand
                    // ownership to the host lock, then return with it still
                    // locked, matching std::condition_variable::wait.
                    std::unique_lock<std::mutex> hostLock(*mutex, std::adopt_lock);
                    condition->condition.wait(hostLock);
                    hostLock.release();
                } catch (const std::system_error& error) {
                    return core::Status::error(
                        core::StatusCode::InternalError,
                        "libc++ condition_variable wait failed: " +
                            std::string(error.what()));
                }
                return core::Status::ok();
            },
            guestAddress);
    }
    if (symbol == "_ZNSt3__111__call_onceERVmPvPFvS2_E") {
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [state](auto& frame) {
                const uint64_t flagAddress = frame.generalPurpose[0];
                const uint64_t argument = frame.generalPurpose[1];
                const uint64_t function = frame.generalPurpose[2];
                const auto once = libCxxOnceFor(flagAddress);
                if (!once) {
                    return core::Status::error(
                        core::StatusCode::InvalidArgument,
                        "libc++ call_once flag is null");
                }
                std::unique_lock<std::mutex> lock(once->mutex);
                if (once->done) return core::Status::ok();
                if (once->running) {
                    once->condition.wait(lock, [&] { return once->done; });
                    return core::Status::ok();
                }
                once->running = true;
                lock.unlock();
                uint64_t ignored = 0;
                auto status = function == 0
                    ? core::Status::ok()
                    : invokeWin32GuestFunction(state, function, argument, ignored);
                lock.lock();
                once->running = false;
                if (!status) {
                    once->condition.notify_all();
                    return status;
                }
                once->done = true;
                once->condition.notify_all();
                return core::Status::ok();
            },
            guestAddress);
    }
    if (symbol == "__dynamic_cast") {
        handled = true;
        return bindWin32ProviderCall(
            "libc++", symbolName, bridge,
            [](auto& frame) {
                // RTTI in guest images uses Darwin's ABI-tagged class type
                // info; without a verified RTTI walker the conservative answer
                // is "cast failed" (nullptr), which callers handle as a
                // normal dynamic_cast mismatch.
                static std::once_flag warned;
                std::call_once(warned, [] {
                    core::logMessage(
                        core::LogLevel::Warning, "libc++",
                        "guest called __dynamic_cast; returning nullptr");
                });
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            },
            guestAddress);
    }

    return core::Status::ok();
}

}  // namespace mosaic::runtime::detail

#endif
