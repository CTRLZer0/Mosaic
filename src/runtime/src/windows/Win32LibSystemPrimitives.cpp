// Mosaic — Win32 libc/pthread primitives for translated Darwin guests.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32LibSystemPrimitives.h"

#if defined(_WIN32)

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <limits>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/process/CommandLimits.h>

#include "Win32DarwinMath.h"
#include "Win32GuestHeap.h"
#include "Win32GuestSynchronization.h"
#include "Win32LibSystemLocale.h"
#include "Win32LibSystemStrings.h"
#include "Win32ProviderBridge.h"
#include "Win32ProviderMemory.h"

namespace mosaic::runtime::detail {
namespace {

constexpr uint64_t kStderrToken = 2;
std::atomic<uint64_t> gNextPThreadToken{1};
thread_local uint64_t gCurrentPThreadToken = 0;

std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}
core::Status invalidMemory(std::string_view operation) {
    return core::Status::error(core::StatusCode::InvalidFormat,
                               std::string(operation) + " touches unmapped guest memory");
}

core::Status bindAssert(std::string_view identity,
                        exec::AArch64HostCallBridge& bridge,
                        uint64_t& guestAddress) {
    return bindWin32ProviderCall("libSystem", identity, bridge, [](auto& frame) {
        std::string functionName, fileName, expression;
        (void)readGuestCString(frame, frame.generalPurpose[0], functionName, "assert function");
        (void)readGuestCString(frame, frame.generalPurpose[1], fileName, "assert file");
        (void)readGuestCString(frame, frame.generalPurpose[3], expression, "assert expression");
        return core::Status::error(
            core::StatusCode::InternalError,
            "guest assertion: " + expression + " at " + fileName + ":" +
                std::to_string(frame.generalPurpose[2]) + " in " + functionName);
    }, guestAddress);
}

core::Status bindFflush(std::string_view identity,
                        exec::AArch64HostCallBridge& bridge,
                        uint64_t& guestAddress) {
    return bindWin32ProviderCall("libSystem", identity, bridge, [](auto& frame) {
        const uint64_t stream = frame.generalPurpose[0];
        const int result = (stream == 0 || stream == kStderrToken) ? std::fflush(stderr) : 0;
        frame.generalPurpose[0] = static_cast<uint64_t>(static_cast<int64_t>(result));
        return core::Status::ok();
    }, guestAddress);
}


}  // namespace

struct Win32LibSystemPrimitives::Impl {
    Win32GuestHeap heap;
    Win32LibSystemLocale locale;
    std::mutex mutex;
    Win32GuestSynchronization synchronization;
    std::unordered_map<std::thread::id, std::unordered_map<uint32_t, uint64_t>> threadLocals;

    uint64_t threadToken() {
        if (gCurrentPThreadToken == 0) {
            gCurrentPThreadToken = gNextPThreadToken.fetch_add(1, std::memory_order_relaxed);
            if (gCurrentPThreadToken == 0)
                gCurrentPThreadToken = gNextPThreadToken.fetch_add(1, std::memory_order_relaxed);
        }
        return gCurrentPThreadToken;
    }
};

namespace {

struct DarwinTLVDescriptor {
    uint64_t function = 0;
    uint32_t key = 0;
    uint32_t offset = 0;
    int32_t initialContentDelta = 0;
    uint32_t initialContentSize = 0;
};
static_assert(sizeof(DarwinTLVDescriptor) == 24);

core::Status bindHeap(std::string_view identity,
                      exec::AArch64HostCallBridge& bridge,
                      Win32GuestHeap& heap,
                      uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(identity));
    return bindWin32ProviderCall("libSystem", identity, bridge,
        [&heap, symbol](auto& frame) {
            if (symbol == "malloc") {
                frame.generalPurpose[0] = heap.allocate(static_cast<size_t>(frame.generalPurpose[0]));
            } else if (symbol == "calloc") {
                frame.generalPurpose[0] = heap.calloc(static_cast<size_t>(frame.generalPurpose[0]),
                                                       static_cast<size_t>(frame.generalPurpose[1]));
            } else if (symbol == "realloc") {
                frame.generalPurpose[0] = heap.reallocate(frame.generalPurpose[0],
                                                           static_cast<size_t>(frame.generalPurpose[1]));
            } else if (symbol == "free") {
                if (frame.generalPurpose[0] != 0) (void)heap.release(frame.generalPurpose[0]);
            } else if (symbol == "aligned_alloc") {
                frame.generalPurpose[0] = heap.allocate(static_cast<size_t>(frame.generalPurpose[1]),
                                                         static_cast<size_t>(frame.generalPurpose[0]));
            } else if (symbol == "malloc_size") {
                frame.generalPurpose[0] = heap.allocationSize(frame.generalPurpose[0]);
            } else {
                return core::Status::error(core::StatusCode::Unsupported,
                                           "unsupported guest heap operation");
            }
            return core::Status::ok();
        }, guestAddress);
}

template <typename State>
core::Status bindTLV(std::string_view identity, exec::AArch64HostCallBridge& bridge,
                     State& state, uint64_t& guestAddress) {
    return bindWin32ProviderCall("libSystem", identity, bridge, [&state](auto& frame) {
        const uint64_t descriptorAddress = frame.generalPurpose[0];
        const auto* bytes = readableGuestBytes(frame, descriptorAddress, sizeof(DarwinTLVDescriptor));
        if (!bytes) return invalidMemory("_tlv_bootstrap");
        DarwinTLVDescriptor descriptor{};
        std::memcpy(&descriptor, bytes, sizeof(descriptor));
        if (descriptor.key == 0 || descriptor.offset > descriptor.initialContentSize)
            return core::Status::error(core::StatusCode::InvalidFormat, "invalid Darwin TLV descriptor");
        uint64_t storage = 0;
        { std::lock_guard guard(state.mutex); storage = state.threadLocals[std::this_thread::get_id()][descriptor.key]; }
        if (storage == 0) {
            storage = state.heap.allocate(descriptor.initialContentSize == 0 ? 1 : descriptor.initialContentSize);
            if (!storage) return core::Status::error(core::StatusCode::ResourceExhausted, "translated TLV allocation failed");
            auto* destination = writableGuestBytes(frame, storage, descriptor.initialContentSize == 0 ? 1 : descriptor.initialContentSize);
            if (!destination) return invalidMemory("_tlv_bootstrap storage");
            std::memset(destination, 0, descriptor.initialContentSize == 0 ? 1 : descriptor.initialContentSize);
            if (descriptor.initialContentDelta != 0 && descriptor.initialContentSize != 0) {
                uint64_t sourceAddress = 0;
                if (!checkedGuestRelativeAddress(
                        descriptorAddress, offsetof(DarwinTLVDescriptor, initialContentDelta),
                        descriptor.initialContentDelta, sourceAddress)) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "Darwin TLV template address overflows");
                }
                const auto* source =
                    readableGuestBytes(frame, sourceAddress, descriptor.initialContentSize);
                if (!source) return invalidMemory("_tlv_bootstrap template");
                std::memcpy(destination, source, descriptor.initialContentSize);
            }
            { std::lock_guard guard(state.mutex); auto& slot = state.threadLocals[std::this_thread::get_id()][descriptor.key]; if (slot == 0) slot = storage; else storage = slot; }
        }
        frame.generalPurpose[0] = storage + descriptor.offset;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindMemory(std::string_view identity,
                        exec::AArch64HostCallBridge& bridge,
                        uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(identity));
    return bindWin32ProviderCall("libSystem", identity, bridge,
        [symbol](auto& frame) {
            if (symbol == "bzero") {
                const size_t length = static_cast<size_t>(frame.generalPurpose[1]);
                if (length == 0) return core::Status::ok();
                auto* destination = writableGuestBytes(frame, frame.generalPurpose[0], length);
                if (!destination) return invalidMemory(symbol);
                std::memset(destination, 0, length);
                return core::Status::ok();
            }
            if (symbol == "memcpy" || symbol == "memmove") {
                const uint64_t destinationAddress = frame.generalPurpose[0];
                const size_t length = static_cast<size_t>(frame.generalPurpose[2]);
                if (length == 0) return core::Status::ok();
                auto* destination = writableGuestBytes(frame, destinationAddress, length);
                const auto* source = readableGuestBytes(frame, frame.generalPurpose[1], length);
                if (!destination || !source) return invalidMemory(symbol);
                if (symbol == "memcpy") std::memcpy(destination, source, length);
                else std::memmove(destination, source, length);
                frame.generalPurpose[0] = destinationAddress;
                return core::Status::ok();
            }
            if (symbol == "memset") {
                const uint64_t destinationAddress = frame.generalPurpose[0];
                const size_t length = static_cast<size_t>(frame.generalPurpose[2]);
                if (length != 0) {
                    auto* destination = writableGuestBytes(frame, destinationAddress, length);
                    if (!destination) return invalidMemory(symbol);
                    std::memset(destination, static_cast<int>(frame.generalPurpose[1]), length);
                }
                frame.generalPurpose[0] = destinationAddress;
                return core::Status::ok();
            }
            if (symbol == "memcmp") {
                const size_t length = static_cast<size_t>(frame.generalPurpose[2]);
                if (length == 0) { frame.generalPurpose[0] = 0; return core::Status::ok(); }
                const auto* left = readableGuestBytes(frame, frame.generalPurpose[0], length);
                const auto* right = readableGuestBytes(frame, frame.generalPurpose[1], length);
                if (!left || !right) return invalidMemory(symbol);
                frame.generalPurpose[0] = static_cast<uint64_t>(
                    static_cast<int64_t>(std::memcmp(left, right, length)));
                return core::Status::ok();
            }
            if (symbol == "memchr") {
                const uint64_t sourceAddress = frame.generalPurpose[0];
                const size_t length = static_cast<size_t>(frame.generalPurpose[2]);
                if (length == 0) { frame.generalPurpose[0] = 0; return core::Status::ok(); }
                const auto* source = readableGuestBytes(frame, sourceAddress, length);
                if (!source) return invalidMemory(symbol);
                const auto* found = static_cast<const uint8_t*>(
                    std::memchr(source, static_cast<int>(frame.generalPurpose[1]), length));
                frame.generalPurpose[0] = found ? sourceAddress + static_cast<uint64_t>(found - source) : 0;
                return core::Status::ok();
            }
            if (symbol == "strlen") {
                std::string value;
                auto status = readGuestCString(frame, frame.generalPurpose[0], value, "strlen string");
                if (!status) return status;
                frame.generalPurpose[0] = value.size();
                return core::Status::ok();
            }
            if (symbol == "strcmp") {
                std::string left, right;
                auto status = readGuestCString(frame, frame.generalPurpose[0], left, "strcmp lhs");
                if (!status) return status;
                status = readGuestCString(frame, frame.generalPurpose[1], right, "strcmp rhs");
                if (!status) return status;
                const int result = left.compare(right);
                frame.generalPurpose[0] = static_cast<uint64_t>(static_cast<int64_t>(result));
                return core::Status::ok();
            }
            return core::Status::error(core::StatusCode::Unsupported,
                                       "unsupported guest memory/string operation");
        }, guestAddress);
}
core::Status bindDiagnosticStdio(std::string_view identity, exec::AArch64HostCallBridge& bridge,
                                      uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(identity));
    return bindWin32ProviderCall("libSystem", identity, bridge, [symbol](auto& frame) {
        FILE* stream = stderr;
        if (symbol == "fputc") {
            frame.generalPurpose[0] = static_cast<uint64_t>(std::fputc(static_cast<int>(frame.generalPurpose[0]), stream));
            return core::Status::ok();
        }
        std::string text;
        const uint64_t stringAddress = symbol == "fputs" ? frame.generalPurpose[0] : frame.generalPurpose[1];
        auto status = readGuestCString(frame, stringAddress, text, std::string(symbol) + " text");
        if (!status) return status;
        const int result = std::fputs(text.c_str(), stream);
        frame.generalPurpose[0] = static_cast<uint64_t>(static_cast<int64_t>(result));
        return core::Status::ok();
    }, guestAddress);
}

template <typename State>
core::Status bindLock(std::string_view identity,
                      exec::AArch64HostCallBridge& bridge,
                      State& state,
                      uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(identity));
    return bindWin32ProviderCall("libSystem", identity, bridge,
        [&state, symbol](auto& frame) {
            constexpr int kEINVAL = 22;
            const uint64_t address = frame.generalPurpose[0];
            if (address == 0 || writableGuestBytes(frame, address, 1) == nullptr) {
                frame.generalPurpose[0] = kEINVAL;
                return core::Status::ok();
            }
            int result = 0;
            core::Status status = core::Status::ok();
            if (symbol == "pthread_mutex_init" || symbol == "pthread_rwlock_init") {
                status = state.synchronization.mutexInit(address, result);
            } else if (symbol == "pthread_mutex_destroy" || symbol == "pthread_rwlock_destroy") {
                status = state.synchronization.mutexDestroy(address, result);
            } else if (symbol == "pthread_mutex_lock" || symbol == "pthread_rwlock_rdlock" ||
                       symbol == "pthread_rwlock_wrlock") {
                status = state.synchronization.mutexLock(address, false, result);
            } else if (symbol == "pthread_mutex_trylock" ||
                       symbol == "pthread_rwlock_tryrdlock" ||
                       symbol == "pthread_rwlock_trywrlock") {
                status = state.synchronization.mutexLock(address, true, result);
            } else if (symbol == "pthread_mutex_unlock" || symbol == "pthread_rwlock_unlock") {
                status = state.synchronization.mutexUnlock(address, result);
            } else {
                return core::Status::error(core::StatusCode::Unsupported,
                                           "unsupported guest pthread lock operation");
            }
            if (!status) return status;
            frame.generalPurpose[0] = static_cast<uint64_t>(result);
            return core::Status::ok();
        }, guestAddress);
}

template <typename State>
core::Status bindThreadPrimitive(std::string_view identity, exec::AArch64HostCallBridge& bridge,
                                 State& state, uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(identity));
    return bindWin32ProviderCall("libSystem", identity, bridge, [&state, symbol](auto& frame) {
        constexpr int kEINVAL = 22;
        if (symbol == "pthread_self") {
            frame.generalPurpose[0] = state.threadToken();
            return core::Status::ok();
        }
        if (symbol == "pthread_mach_thread_np") {
            frame.generalPurpose[0] &= 0xffffffffU;
            return core::Status::ok();
        }
        if (symbol == "pthread_cond_destroy") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        int result = 0;
        if (symbol == "pthread_cond_broadcast" ||
            symbol == "pthread_cond_signal") {
            const uint64_t condition = frame.generalPurpose[0];
            if (condition == 0 || writableGuestBytes(frame, condition, 1) == nullptr) {
                frame.generalPurpose[0] = kEINVAL;
                return core::Status::ok();
            }
            auto status = state.synchronization.conditionBroadcast(condition, result);
            if (!status) return status;
            frame.generalPurpose[0] = static_cast<uint64_t>(result);
            return core::Status::ok();
        }
        if (symbol == "pthread_cond_wait") {
            const uint64_t condition = frame.generalPurpose[0];
            const uint64_t mutex = frame.generalPurpose[1];
            if (condition == 0 || mutex == 0 ||
                writableGuestBytes(frame, condition, 1) == nullptr ||
                writableGuestBytes(frame, mutex, 1) == nullptr) {
                frame.generalPurpose[0] = kEINVAL;
                return core::Status::ok();
            }
            auto status = state.synchronization.conditionWait(condition, mutex, result);
            if (!status) return status;
            frame.generalPurpose[0] = static_cast<uint64_t>(result);
            return core::Status::ok();
        }
        if (symbol == "pthread_cond_timedwait" ||
            symbol == "pthread_cond_timedwait_relative_np") {
            const uint64_t condition = frame.generalPurpose[0];
            const uint64_t mutex = frame.generalPurpose[1];
            const uint64_t deadlineAddress = frame.generalPurpose[2];
            if (condition == 0 || mutex == 0 || deadlineAddress == 0 ||
                writableGuestBytes(frame, condition, 1) == nullptr ||
                writableGuestBytes(frame, mutex, 1) == nullptr) {
                frame.generalPurpose[0] = kEINVAL;
                return core::Status::ok();
            }
            // Darwin timespec: int64 tv_sec followed by int64 tv_nsec.
            const auto* bytes = readableGuestBytes(frame, deadlineAddress, 16);
            if (bytes == nullptr) return invalidMemory(symbol);
            int64_t seconds = 0;
            int64_t nanoseconds = 0;
            std::memcpy(&seconds, bytes, sizeof(seconds));
            std::memcpy(&nanoseconds, bytes + sizeof(seconds), sizeof(nanoseconds));
            if (symbol == "pthread_cond_timedwait_relative_np") {
                if (seconds < 0 || nanoseconds < 0 ||
                    nanoseconds >= 1000000000LL) {
                    frame.generalPurpose[0] = kEINVAL;
                    return core::Status::ok();
                }
                const auto now = std::chrono::system_clock::now().time_since_epoch();
                const int64_t nowSeconds =
                    std::chrono::duration_cast<std::chrono::seconds>(now).count();
                const int64_t nowNanos =
                    std::chrono::duration_cast<std::chrono::nanoseconds>(
                        now - std::chrono::seconds(nowSeconds)).count();
                seconds = nowSeconds + seconds;
                nanoseconds = nowNanos + nanoseconds;
                if (nanoseconds >= 1000000000LL) {
                    nanoseconds -= 1000000000LL;
                    ++seconds;
                }
            }
            auto status = state.synchronization.conditionTimedWait(
                condition, mutex, seconds, nanoseconds, result);
            if (!status) return status;
            frame.generalPurpose[0] = static_cast<uint64_t>(result);
            return core::Status::ok();
        }
        return core::Status::error(core::StatusCode::Unsupported,
                                   "unsupported translated pthread primitive: " + symbol);
    }, guestAddress);
}

core::Status bindPathComponent(std::string_view identity,
                               exec::AArch64HostCallBridge& bridge,
                               uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(identity));
    return bindWin32ProviderCall("libSystem", identity, bridge, [symbol](auto& frame) {
        const uint64_t address = frame.generalPurpose[0];
        std::string path;
        auto status = readGuestCString(frame, address, path, symbol + " path");
        if (!status) return status;
        if (path.empty()) path = ".";
        while (path.size() > 1 && path.back() == '/') path.pop_back();
        auto* bytes = writableGuestBytes(frame, address, path.size() + 1U);
        if (bytes == nullptr) return invalidMemory(symbol);
        std::memcpy(bytes, path.c_str(), path.size() + 1U);
        if (symbol == "basename") {
            if (path == "/") { frame.generalPurpose[0] = address; return core::Status::ok(); }
            const size_t slash = path.find_last_of('/');
            frame.generalPurpose[0] = slash == std::string::npos ? address : address + slash + 1U;
            return core::Status::ok();
        }
        const size_t slash = path.find_last_of('/');
        std::string result;
        if (slash == std::string::npos) result = ".";
        else if (slash == 0) result = "/";
        else {
            size_t end = slash;
            while (end > 1 && path[end - 1] == '/') --end;
            result.assign(path.data(), end);
        }
        auto* destination = writableGuestBytes(frame, address, result.size() + 1U);
        if (destination == nullptr) return invalidMemory(symbol);
        std::memcpy(destination, result.c_str(), result.size() + 1U);
        frame.generalPurpose[0] = address;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindRealpath(std::string_view identity,
                          exec::AArch64HostCallBridge& bridge,
                          Win32GuestHeap& heap,
                          uint64_t& guestAddress) {
    return bindWin32ProviderCall("libSystem", identity, bridge, [&heap](auto& frame) {
        std::string input;
        auto status = readGuestCString(frame, frame.generalPurpose[0], input, "realpath input");
        if (!status) return status;
        std::error_code error;
        auto canonical = std::filesystem::weakly_canonical(std::filesystem::path(input), error);
        if (error || canonical.empty()) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        const std::string resolved = canonical.generic_string();
        const size_t bytes = resolved.size() + 1U;
        uint64_t outputAddress = frame.generalPurpose[1];
        if (outputAddress == 0) {
            outputAddress = heap.allocate(bytes);
            if (outputAddress == 0) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
        }
        auto* output = writableGuestBytes(frame, outputAddress, bytes);
        if (output == nullptr) return invalidMemory("realpath output");
        std::memcpy(output, resolved.c_str(), bytes);
        frame.generalPurpose[0] = outputAddress;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindSnprintf(std::string_view identity,
                          exec::AArch64HostCallBridge& bridge,
                          uint64_t& guestAddress) {
    return bindWin32ProviderCall("libSystem", identity, bridge, [](auto& frame) {
        const uint64_t destinationAddress = frame.generalPurpose[0];
        const size_t capacity = static_cast<size_t>(frame.generalPurpose[1]);
        std::string format;
        auto status = readGuestCString(frame, frame.generalPurpose[2], format, "snprintf format");
        if (!status) return status;
        if (format.find('%') != std::string::npos && format.find("%%") == std::string::npos) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "guest snprintf requires unsupported variadic formatting");
        }
        std::string rendered;
        rendered.reserve(format.size());
        for (size_t index = 0; index < format.size(); ++index) {
            if (format[index] != '%') { rendered.push_back(format[index]); continue; }
            if (index + 1 >= format.size() || format[index + 1] != '%') {
                return core::Status::error(core::StatusCode::Unsupported,
                                           "guest snprintf variadic conversion is not implemented");
            }
            rendered.push_back('%');
            ++index;
        }
        if (capacity != 0) {
            auto* destination = writableGuestBytes(frame, destinationAddress, capacity);
            if (!destination) return invalidMemory("snprintf");
            const size_t copied = std::min(capacity - 1U, rendered.size());
            std::memcpy(destination, rendered.data(), copied);
            destination[copied] = '\0';
        }
        frame.generalPurpose[0] = rendered.size();
        return core::Status::ok();
    }, guestAddress);
}

}  // namespace

Win32LibSystemPrimitives::Win32LibSystemPrimitives() = default;
Win32LibSystemPrimitives::~Win32LibSystemPrimitives() = default;
core::Status Win32LibSystemPrimitives::initialize() {
    if (impl_) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "libSystem primitives already initialized");
    }
    auto state = std::make_unique<Impl>();
    auto status = state->heap.initialize();
    if (!status) return status;
    status = state->locale.initialize(state->heap);
    if (!status) return status;
    impl_ = std::move(state);
    return core::Status::ok();
}

core::Status Win32LibSystemPrimitives::bind(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress,
    bool& handled) {
    handled = true;
    if (!impl_) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "libSystem primitives are not initialized");
    }
    bool localeHandled = false;
    auto localeStatus = impl_->locale.bind(symbolName, bridge, guestAddress, localeHandled);
    if (!localeStatus) return localeStatus;
    if (localeHandled) return core::Status::ok();
    bool stringHandled = false;
    auto stringStatus = bindWin32LibSystemString(
        symbolName, bridge, impl_->heap, guestAddress, stringHandled);
    if (!stringStatus) return stringStatus;
    if (stringHandled) return core::Status::ok();
    const auto symbol = bareSymbol(symbolName);
    if (symbol == "__assert_rtn") return bindAssert(symbolName, bridge, guestAddress);
    if (symbol == "_tlv_bootstrap") return bindTLV(symbolName, bridge, *impl_, guestAddress);
    if (symbol == "fflush") return bindFflush(symbolName, bridge, guestAddress);
    {
        bool mathHandled = false;
        auto mathStatus = bindWin32DarwinMathSymbol(
            "libSystem", symbolName, bridge, guestAddress, mathHandled);
        if (!mathStatus) return mathStatus;
        if (mathHandled) return core::Status::ok();
    }
    if (symbol == "fputc" || symbol == "fputs" || symbol == "vfprintf")
        return bindDiagnosticStdio(symbolName, bridge, guestAddress);
    if (symbol == "pthread_self" || symbol == "pthread_mach_thread_np" ||
        symbol == "pthread_cond_broadcast" || symbol == "pthread_cond_signal" ||
        symbol == "pthread_cond_destroy" || symbol == "pthread_cond_wait" ||
        symbol == "pthread_cond_timedwait" ||
        symbol == "pthread_cond_timedwait_relative_np")
        return bindThreadPrimitive(symbolName, bridge, *impl_, guestAddress);
    if (symbol == "malloc" || symbol == "calloc" || symbol == "realloc" ||
        symbol == "free" || symbol == "aligned_alloc" || symbol == "malloc_size") {
        return bindHeap(symbolName, bridge, impl_->heap, guestAddress);
    }
    if (symbol == "posix_memalign") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge,
            [&heap = impl_->heap](auto& frame) {
                const uint64_t out = frame.generalPurpose[0];
                const size_t alignment = static_cast<size_t>(frame.generalPurpose[1]);
                const size_t size = static_cast<size_t>(frame.generalPurpose[2]);
                if (out == 0 || alignment == 0 ||
                    (alignment & (alignment - 1)) != 0 ||
                    alignment % sizeof(void*) != 0) {
                    frame.generalPurpose[0] = 22;  // EINVAL
                    return core::Status::ok();
                }
                auto* slot = writableGuestBytes(frame, out, sizeof(uint64_t));
                if (slot == nullptr) {
                    return core::Status::error(
                        core::StatusCode::InvalidFormat,
                        "posix_memalign out-parameter is unmapped");
                }
                const uint64_t memory = heap.allocate(size == 0 ? 1 : size, alignment);
                if (memory == 0) {
                    frame.generalPurpose[0] = 12;  // ENOMEM
                    return core::Status::ok();
                }
                std::memcpy(slot, &memory, sizeof(memory));
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "bzero" || symbol == "memcpy" || symbol == "memmove" ||
        symbol == "memset" || symbol == "memcmp" || symbol == "memchr" ||
        symbol == "strlen" || symbol == "strcmp") {
        return bindMemory(symbolName, bridge, guestAddress);
    }
    if (symbol == "pthread_mutex_init" || symbol == "pthread_mutex_destroy" ||
        symbol == "pthread_mutex_lock" || symbol == "pthread_mutex_trylock" ||
        symbol == "pthread_mutex_unlock" || symbol == "pthread_rwlock_init" ||
        symbol == "pthread_rwlock_destroy" || symbol == "pthread_rwlock_rdlock" ||
        symbol == "pthread_rwlock_wrlock" || symbol == "pthread_rwlock_unlock" ||
        symbol == "pthread_rwlock_tryrdlock" || symbol == "pthread_rwlock_trywrlock") {
        return bindLock(symbolName, bridge, *impl_, guestAddress);
    }
    if (symbol == "dirname" || symbol == "basename")
        return bindPathComponent(symbolName, bridge, guestAddress);
    if (symbol == "realpath" || symbol == "realpath$DARWIN_EXTSN")
        return bindRealpath(symbolName, bridge, impl_->heap, guestAddress);
    if (symbol == "snprintf") return bindSnprintf(symbolName, bridge, guestAddress);
    handled = false;
    return core::Status::ok();
}

core::Status Win32LibSystemPrimitives::cloneCStringVector(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t sourceArray,
    std::string_view fallbackFirst, uint64_t& clonedArray, size_t& count,
    std::vector<std::string>* clonedEntries) {
    clonedArray = 0;
    count = 0;
    if (clonedEntries != nullptr) clonedEntries->clear();
    if (!impl_) return core::Status::error(core::StatusCode::InvalidArgument,
                                           "libSystem primitives are not initialized");

    std::vector<std::string> entries;
    size_t textBytes = 0;
    bool terminated = sourceArray == 0;
    try {
        if (sourceArray != 0) {
            entries.reserve(MOSAIC_COMMAND_MAX_VECTOR_ENTRIES);
            for (size_t index = 0; index < MOSAIC_COMMAND_MAX_VECTOR_ENTRIES; ++index) {
                uint64_t slotAddress = 0;
                if (!checkedGuestRelativeAddress(sourceArray, index * sizeof(uint64_t), 0,
                                                 slotAddress)) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "exec string vector address overflows");
                }
                const auto* bytes = readableGuestBytes(frame, slotAddress, sizeof(uint64_t));
                if (bytes == nullptr) return invalidMemory("exec string vector");
                uint64_t pointer = 0;
                std::memcpy(&pointer, bytes, sizeof(pointer));
                if (pointer == 0) { terminated = true; break; }
                std::string value;
                auto status = readGuestCString(frame, pointer, value, "exec string vector entry",
                                               MOSAIC_COMMAND_MAX_ENTRY_BYTES);
                if (!status) return status;
                if (value.size() + 1U > MOSAIC_COMMAND_MAX_TEXT_BYTES - textBytes) {
                    return core::Status::error(core::StatusCode::ResourceExhausted,
                                               "exec string vector exceeds the text budget");
                }
                textBytes += value.size() + 1U;
                entries.push_back(std::move(value));
            }
            if (!terminated) {
                return core::Status::error(core::StatusCode::ResourceExhausted,
                                           "exec string vector exceeds the entry limit");
            }
        }
        if (entries.empty() && !fallbackFirst.empty()) {
            if (fallbackFirst.size() + 1U > MOSAIC_COMMAND_MAX_TEXT_BYTES) {
                return core::Status::error(core::StatusCode::ResourceExhausted,
                                           "exec fallback string exceeds the text budget");
            }
            entries.emplace_back(fallbackFirst);
        }

        std::vector<uint64_t> pointers;
        std::vector<uint64_t> allocatedStrings;
        pointers.reserve(entries.size() + 1U);
        allocatedStrings.reserve(entries.size());
        const auto rollbackStrings = [&]() noexcept {
            for (const uint64_t address : allocatedStrings) (void)impl_->heap.release(address);
        };
        for (const auto& entry : entries) {
            const uint64_t address = impl_->heap.allocate(entry.size() + 1U, 1U);
            if (address == 0) {
                rollbackStrings();
                return core::Status::error(core::StatusCode::ResourceExhausted,
                                           "exec string allocation failed");
            }
            allocatedStrings.push_back(address);
            auto* destination = impl_->heap.hostBase() +
                static_cast<size_t>(address - impl_->heap.guestBase());
            std::memcpy(destination, entry.c_str(), entry.size() + 1U);
            pointers.push_back(address);
        }
        pointers.push_back(0);
        const uint64_t arrayAddress =
            impl_->heap.allocate(pointers.size() * sizeof(uint64_t), alignof(uint64_t));
        if (arrayAddress == 0) {
            rollbackStrings();
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "exec pointer-vector allocation failed");
        }
        auto* array = impl_->heap.hostBase() +
            static_cast<size_t>(arrayAddress - impl_->heap.guestBase());
        std::memcpy(array, pointers.data(), pointers.size() * sizeof(uint64_t));
        try {
            if (clonedEntries != nullptr) *clonedEntries = entries;
        } catch (...) {
            (void)impl_->heap.release(arrayAddress);
            rollbackStrings();
            throw;
        }
        clonedArray = arrayAddress;
        count = entries.size();
        return core::Status::ok();
    } catch (const std::bad_alloc&) {
        clonedArray = 0;
        count = 0;
        if (clonedEntries != nullptr) clonedEntries->clear();
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "exec string vector exhausted host memory");
    } catch (const std::length_error&) {
        clonedArray = 0;
        count = 0;
        if (clonedEntries != nullptr) clonedEntries->clear();
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "exec string vector exceeds host container limits");
    }
}

uint64_t Win32LibSystemPrimitives::heapAddress() const noexcept {
    return impl_ ? impl_->heap.guestBase() : 0;
}

size_t Win32LibSystemPrimitives::heapSize() const noexcept {
    return impl_ ? impl_->heap.capacity() : 0;
}

uint64_t Win32LibSystemPrimitives::allocateGuestMemory(size_t size,
                                                       size_t alignment) {
    return impl_ ? impl_->heap.allocate(size, alignment) : 0;
}

uint64_t Win32LibSystemPrimitives::reallocateGuestMemory(uint64_t address,
                                                         size_t size) {
    return impl_ ? impl_->heap.reallocate(address, size) : 0;
}

bool Win32LibSystemPrimitives::releaseGuestMemory(uint64_t address) {
    return impl_ ? impl_->heap.release(address) : false;
}

uint64_t Win32LibSystemPrimitives::currentThreadToken() {
    return impl_ ? impl_->threadToken() : 0;
}

uint64_t Win32LibSystemPrimitives::allocateThreadToken() {
    uint64_t token = gNextPThreadToken.fetch_add(1, std::memory_order_relaxed);
    if (token == 0) token = gNextPThreadToken.fetch_add(1, std::memory_order_relaxed);
    return token;
}

void Win32LibSystemPrimitives::adoptCurrentThreadToken(uint64_t token) {
    if (token != 0) gCurrentPThreadToken = token;
}

}  // namespace mosaic::runtime::detail

#endif
