// Mosaic - Win32 libc++ runtime surface for translated Darwin guests.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32LibCxxProvider.h"

#if defined(_WIN32)

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <intrin.h>
#include <memory>
#include <string>
#include <string_view>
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

    // Itanium operator new/delete. libc++'s std::string and containers route
    // their storage through these, so they must share the guest heap instead
    // of the host CRT heap.
    if (symbol == "_Znwm" || symbol == "_ZnwmSt11align_val_t") {
        const bool aligned = symbol == "_ZnwmSt11align_val_t";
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
                if (!readGuestCString(frame, frame.generalPurpose[2], input)) {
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
                if (!readGuestBytesString(frame, frame.generalPurpose[2],
                                          static_cast<size_t>(frame.generalPurpose[3]),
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
                const size_t count = static_cast<size_t>(frame.generalPurpose[2]);
                if (count > kMaximumGuestString) {
                    return core::Status::error(core::StatusCode::InvalidArgument,
                                               "libc++ string append count is too large");
                }
                text.append(count, static_cast<char>(frame.generalPurpose[3] & 0xffU));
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
                if (!readGuestCString(frame, frame.generalPurpose[2], input)) {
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
                const size_t position = static_cast<size_t>(frame.generalPurpose[2]);
                std::string input;
                if (position > text.size() ||
                    !readGuestCString(frame, frame.generalPurpose[3], input)) {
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
                const size_t position = static_cast<size_t>(frame.generalPurpose[2]);
                std::string input;
                if (position > text.size() ||
                    !readGuestBytesString(frame, frame.generalPurpose[3],
                                          static_cast<size_t>(frame.generalPurpose[4]),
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
    if (symbol == "_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE9push_backEc") {
        handled = true;
        return bindStringMutation(
            symbolName, bridge, heap,
            [](auto& frame, std::string& text) {
                text.push_back(static_cast<char>(frame.generalPurpose[2] & 0xffU));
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
                    readableStringObject(frame, frame.generalPurpose[2]);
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
                const size_t requested = static_cast<size_t>(frame.generalPurpose[2]);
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
        symbol == "_ZNSt3__19to_stringEm" ||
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

    return core::Status::ok();
}

}  // namespace mosaic::runtime::detail

#endif
