#include <CAbi32RecipeRuntime.h>

#include <AOT32MemoryArena.h>
#include <Legacy32GuestHeap.h>
#include "host/Legacy32HostServices.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <vector>

#if defined(__APPLE__)
#include <netdb.h>
#endif

namespace mosaic::legacy32 {
namespace {

constexpr std::size_t kMaximumFormatBytes = 1U * 1024U * 1024U;
constexpr std::size_t kMaximumNetworkStringBytes = 1U * 1024U * 1024U;
constexpr std::size_t kMaximumAddrInfoNodes = 256U;
constexpr std::size_t kGuestAddrInfoBytes = 32U;

uint32_t decodeU32(std::span<const uint8_t> bytes) {
    return static_cast<uint32_t>(bytes[0]) | (static_cast<uint32_t>(bytes[1]) << 8U) |
           (static_cast<uint32_t>(bytes[2]) << 16U) | (static_cast<uint32_t>(bytes[3]) << 24U);
}

void encodeU32(uint32_t value, std::span<uint8_t> bytes) {
    bytes[0] = static_cast<uint8_t>(value);
    bytes[1] = static_cast<uint8_t>(value >> 8U);
    bytes[2] = static_cast<uint8_t>(value >> 16U);
    bytes[3] = static_cast<uint8_t>(value >> 24U);
}

core::Status unsupported(std::string_view recipe) {
    std::string message = "Legacy32 C ABI recipe is not implemented: ";
    message.append(recipe);
    return core::Status::error(core::StatusCode::Unsupported, message);
}

} // namespace

core::Status CAbi32RecipeRuntime::invoke(const CAbi32Record& contract, Arm32State& state,
                                         const CAbi32VariadicFormatter& formatter) {
    if (contract.recipe.empty())
        return unsupported("<none>");
    if (contract.recipe == "printf-buffer")
        return invokePrintfBuffer(state, formatter);
    if (contract.recipe == "guest-memory-copy-checked")
        return invokeCheckedMemoryCopy(state);
    if (contract.recipe == "guest-memory-set-checked")
        return invokeCheckedMemorySet(state);
    if (contract.recipe == "time-seconds")
        return invokeTimeSeconds(state);
    if (contract.recipe == "random-u32")
        return invokeRandomU32(state);
    if (contract.recipe == "random-uniform-u32")
        return invokeRandomUniformU32(state);
    if (contract.recipe.starts_with("compiler-"))
        return invokeCompilerIntegerArithmetic(contract.recipe, state);
    if (contract.recipe == "netdb-getaddrinfo")
        return invokeGetAddrInfo(state);
    if (contract.recipe == "netdb-freeaddrinfo")
        return invokeFreeAddrInfo(state);
    if (contract.recipe == "netdb-gai-strerror")
        return invokeGaiStrError(state);
    if (contract.recipe == "socket-create")
        return invokeSocketCreate(state);
    if (contract.recipe == "socket-connect")
        return invokeSocketConnect(state);
    if (contract.recipe == "socket-send")
        return invokeSocketSend(state);
    if (contract.recipe == "socket-recv")
        return invokeSocketReceive(state);
    if (contract.recipe == "socket-set-option")
        return invokeSocketSetOption(state);
    if (contract.recipe == "fd-close")
        return invokeFdClose(state);
    if (contract.recipe == "pthread-mutex-lock")
        return invokePthreadMutexLock(state);
    if (contract.recipe == "pthread-mutex-unlock")
        return invokePthreadMutexUnlock(state);
    if (contract.recipe.starts_with("sqlite-"))
        return sqlite_.invoke(contract.recipe, state);
    if (contract.recipe == "block-object-assign")
        return blocks_.objectAssign(state.r[0], state.r[1], static_cast<int32_t>(state.r[2]));
    if (contract.recipe == "block-object-dispose")
        return blocks_.objectDispose(state.r[0], static_cast<int32_t>(state.r[1]));
    if (contract.recipe == "cgrect-inset")
        return invokeCGRectInset(state);
    if (contract.recipe.starts_with("cgrect-scalar-"))
        return invokeCGRectScalar(contract.recipe, state);
    if (contract.recipe == "cgrect-contains-point")
        return invokeCGRectContainsPoint(state);
    if (contract.recipe == "cgrect-is-empty")
        return invokeCGRectIsEmpty(state);
    return unsupported(contract.recipe);
}

core::Status CAbi32RecipeRuntime::invokePrintfBuffer(Arm32State& state,
                                                     const CAbi32VariadicFormatter& formatter) {
    const uint32_t destination = state.r[0];
    const uint32_t capacity = state.r[1];
    const uint32_t formatAddress = state.r[2];

    std::string format;
    auto status = memory_.readCString(formatAddress, kMaximumFormatBytes, format);
    if (!status)
        return status;

    std::string output;
    status = formatter(format, state, 3U, false, output);
    if (!status)
        return status;
    if (output.size() > static_cast<std::size_t>(std::numeric_limits<int32_t>::max())) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "printf-buffer result exceeds ARM32 int range");
    }

    if (capacity != 0U) {
        const std::size_t writable =
            std::min<std::size_t>(output.size(), static_cast<std::size_t>(capacity - 1U));
        const std::size_t total = writable + 1U;
        status = memory_.validate(destination, total, MemoryAccess::Write);
        if (!status)
            return status;

        std::vector<uint8_t> bytes(total, 0U);
        std::copy_n(reinterpret_cast<const uint8_t*>(output.data()), writable, bytes.begin());
        status = memory_.write(destination, bytes);
        if (!status)
            return status;
    }

    state.r[0] = static_cast<uint32_t>(static_cast<int32_t>(output.size()));
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeCheckedMemoryCopy(Arm32State& state) {
    const uint32_t destination = state.r[0];
    const uint32_t source = state.r[1];
    const uint32_t length = state.r[2];
    const uint32_t objectSize = state.r[3];
    if (objectSize != std::numeric_limits<uint32_t>::max() && length > objectSize) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "fortified memcpy destination bounds check failed");
    }
    if (length == 0U) {
        state.r[0] = destination;
        return core::Status::ok();
    }
    auto status = memory_.validate(destination, length, MemoryAccess::Write);
    if (!status)
        return status;
    status = memory_.validate(source, length, MemoryAccess::Read);
    if (!status)
        return status;
    const uint64_t destinationEnd = static_cast<uint64_t>(destination) + length;
    const uint64_t sourceEnd = static_cast<uint64_t>(source) + length;
    if (destination < sourceEnd && source < destinationEnd) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "fortified memcpy received overlapping guest ranges");
    }
    std::memcpy(memory_.base() + destination, memory_.base() + source, length);
    state.r[0] = destination;
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeCheckedMemorySet(Arm32State& state) {
    const uint32_t destination = state.r[0];
    const uint32_t byte = state.r[1] & 0xffU;
    const uint32_t length = state.r[2];
    const uint32_t objectSize = state.r[3];
    if (objectSize != std::numeric_limits<uint32_t>::max() && length > objectSize) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "fortified memset destination bounds check failed");
    }
    if (length != 0U) {
        auto status = memory_.validate(destination, length, MemoryAccess::Write);
        if (!status)
            return status;
        std::memset(memory_.base() + destination, static_cast<int>(byte), length);
    }
    state.r[0] = destination;
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeTimeSeconds(Arm32State& state) {
    const auto now = std::chrono::system_clock::now();
    const auto seconds =
        std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count();
    if (seconds < std::numeric_limits<int32_t>::min() ||
        seconds > std::numeric_limits<int32_t>::max()) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "ARM32 time_t cannot represent host wall-clock time");
    }
    const uint32_t guestValue = static_cast<uint32_t>(static_cast<int32_t>(seconds));
    if (state.r[0] != 0U) {
        std::array<uint8_t, sizeof(uint32_t)> bytes{};
        encodeU32(guestValue, bytes);
        auto status = memory_.write(state.r[0], bytes);
        if (!status)
            return status;
    }
    state.r[0] = guestValue;
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeRandomU32(Arm32State& state) {
    std::array<uint8_t, sizeof(uint32_t)> bytes{};
    if (!host::secureRandomBytes(bytes)) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "secure random source is unavailable");
    }
    state.r[0] = decodeU32(bytes);
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeRandomUniformU32(Arm32State& state) {
    const uint32_t upperBound = state.r[0];
    if (upperBound < 2U) {
        state.r[0] = 0U;
        return core::Status::ok();
    }

    // Rejection sampling avoids modulo bias while preserving arc4random_uniform semantics.
    const uint32_t minimum = static_cast<uint32_t>(-upperBound) % upperBound;
    for (;;) {
        Arm32State randomState{};
        auto status = invokeRandomU32(randomState);
        if (!status)
            return status;
        const uint32_t value = randomState.r[0];
        if (value >= minimum) {
            state.r[0] = value % upperBound;
            return core::Status::ok();
        }
    }
}

core::Status CAbi32RecipeRuntime::invokeCompilerIntegerArithmetic(std::string_view recipe,
                                                                  Arm32State& state) {
    const auto writeU64 = [&](uint64_t value) {
        state.r[0] = static_cast<uint32_t>(value);
        state.r[1] = static_cast<uint32_t>(value >> 32U);
    };
    if (recipe == "compiler-udiv-u64" || recipe == "compiler-div-i64") {
        const uint64_t lhsBits =
            static_cast<uint64_t>(state.r[0]) | (static_cast<uint64_t>(state.r[1]) << 32U);
        const uint64_t rhsBits =
            static_cast<uint64_t>(state.r[2]) | (static_cast<uint64_t>(state.r[3]) << 32U);
        if (rhsBits == 0U) {
            return core::Status::error(core::StatusCode::InvalidArgument,
                                       "compiler integer division by zero");
        }
        if (recipe == "compiler-udiv-u64") {
            writeU64(lhsBits / rhsBits);
            return core::Status::ok();
        }
        const int64_t lhs = static_cast<int64_t>(lhsBits);
        const int64_t rhs = static_cast<int64_t>(rhsBits);
        if (lhs == std::numeric_limits<int64_t>::min() && rhs == -1) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "compiler signed 64-bit division overflows");
        }
        writeU64(static_cast<uint64_t>(lhs / rhs));
        return core::Status::ok();
    }

    const uint32_t lhs = state.r[0];
    const uint32_t rhs = state.r[1];
    if (rhs == 0U) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "compiler integer division by zero");
    }
    if (recipe == "compiler-udiv-u32")
        state.r[0] = lhs / rhs;
    else if (recipe == "compiler-umod-u32")
        state.r[0] = lhs % rhs;
    else if (recipe == "compiler-div-i32") {
        const int32_t signedLhs = static_cast<int32_t>(lhs);
        const int32_t signedRhs = static_cast<int32_t>(rhs);
        if (signedLhs == std::numeric_limits<int32_t>::min() && signedRhs == -1) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "compiler signed 32-bit division overflows");
        }
        state.r[0] = static_cast<uint32_t>(signedLhs / signedRhs);
    } else {
        return unsupported(recipe);
    }
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeGetAddrInfo(Arm32State& state) {
#if !defined(__APPLE__)
    (void)state;
    return unsupported("netdb-getaddrinfo on this host");
#else
    if (state.r[3] == 0U)
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "getaddrinfo received a null result pointer");
    auto status = memory_.validate(state.r[3], sizeof(uint32_t), MemoryAccess::Write);
    if (!status)
        return status;
    std::array<uint8_t, sizeof(uint32_t)> zero{};
    status = memory_.write(state.r[3], zero);
    if (!status)
        return status;

    std::string node;
    std::string service;
    if (state.r[0] != 0U) {
        status = memory_.readCString(state.r[0], kMaximumNetworkStringBytes, node);
        if (!status)
            return status;
    }
    if (state.r[1] != 0U) {
        status = memory_.readCString(state.r[1], kMaximumNetworkStringBytes, service);
        if (!status)
            return status;
    }

    addrinfo hostHints{};
    const addrinfo* hostHintsPointer = nullptr;
    if (state.r[2] != 0U) {
        std::array<uint8_t, kGuestAddrInfoBytes> guestHints{};
        status = memory_.read(state.r[2], guestHints);
        if (!status)
            return status;
        if (decodeU32(std::span<const uint8_t>(guestHints).subspan(16, 4)) != 0U ||
            decodeU32(std::span<const uint8_t>(guestHints).subspan(20, 4)) != 0U ||
            decodeU32(std::span<const uint8_t>(guestHints).subspan(24, 4)) != 0U ||
            decodeU32(std::span<const uint8_t>(guestHints).subspan(28, 4)) != 0U) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "getaddrinfo guest hints contain pointer/address fields");
        }
        hostHints.ai_flags =
            static_cast<int32_t>(decodeU32(std::span<const uint8_t>(guestHints).subspan(0, 4)));
        hostHints.ai_family =
            static_cast<int32_t>(decodeU32(std::span<const uint8_t>(guestHints).subspan(4, 4)));
        hostHints.ai_socktype =
            static_cast<int32_t>(decodeU32(std::span<const uint8_t>(guestHints).subspan(8, 4)));
        hostHints.ai_protocol =
            static_cast<int32_t>(decodeU32(std::span<const uint8_t>(guestHints).subspan(12, 4)));
        hostHintsPointer = &hostHints;
    }

    addrinfo* hostResults = nullptr;
    const int hostResult =
        ::getaddrinfo(state.r[0] == 0U ? nullptr : node.c_str(),
                      state.r[1] == 0U ? nullptr : service.c_str(), hostHintsPointer, &hostResults);
    std::unique_ptr<addrinfo, decltype(&::freeaddrinfo)> results(hostResults, ::freeaddrinfo);
    if (hostResult != 0) {
        state.r[0] = static_cast<uint32_t>(static_cast<int32_t>(hostResult));
        return core::Status::ok();
    }

    struct GuestNode {
        uint32_t node = 0;
        uint32_t address = 0;
        uint32_t canonicalName = 0;
        const addrinfo* host = nullptr;
    };
    std::vector<GuestNode> nodes;
    std::vector<uint32_t> allocations;
    auto rollback = [&] {
        for (auto it = allocations.rbegin(); it != allocations.rend(); ++it)
            (void)heap_.deallocate(*it);
    };

    for (const addrinfo* current = hostResults; current != nullptr; current = current->ai_next) {
        if (nodes.size() >= kMaximumAddrInfoNodes) {
            rollback();
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "getaddrinfo result exceeds guest node safety limit");
        }
        if (current->ai_addrlen > 1024U ||
            (current->ai_addrlen != 0U && current->ai_addr == nullptr)) {
            rollback();
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "getaddrinfo host result has an invalid socket address");
        }

        GuestNode guest;
        guest.host = current;
        status = heap_.allocateZeroed(1U, kGuestAddrInfoBytes, guest.node);
        if (!status) {
            rollback();
            return status;
        }
        allocations.push_back(guest.node);
        if (current->ai_addrlen != 0U) {
            status = heap_.allocate(current->ai_addrlen, guest.address);
            if (!status) {
                rollback();
                return status;
            }
            allocations.push_back(guest.address);
            const auto* bytes = reinterpret_cast<const uint8_t*>(current->ai_addr);
            status =
                memory_.write(guest.address, std::span<const uint8_t>(bytes, current->ai_addrlen));
            if (!status) {
                rollback();
                return status;
            }
        }
        if (current->ai_canonname != nullptr) {
            const std::size_t length = std::strlen(current->ai_canonname);
            if (length >= kMaximumNetworkStringBytes) {
                rollback();
                return core::Status::error(core::StatusCode::ResourceExhausted,
                                           "getaddrinfo canonical name exceeds safety limit");
            }
            status = heap_.allocate(length + 1U, guest.canonicalName);
            if (!status) {
                rollback();
                return status;
            }
            allocations.push_back(guest.canonicalName);
            status = memory_.write(
                guest.canonicalName,
                std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(current->ai_canonname),
                                         length + 1U));
            if (!status) {
                rollback();
                return status;
            }
        }
        nodes.push_back(guest);
    }

    for (std::size_t index = 0; index < nodes.size(); ++index) {
        const auto& guest = nodes[index];
        const auto& host = *guest.host;
        std::array<uint8_t, kGuestAddrInfoBytes> bytes{};
        encodeU32(static_cast<uint32_t>(host.ai_flags), std::span<uint8_t>(bytes).subspan(0, 4));
        encodeU32(static_cast<uint32_t>(host.ai_family), std::span<uint8_t>(bytes).subspan(4, 4));
        encodeU32(static_cast<uint32_t>(host.ai_socktype), std::span<uint8_t>(bytes).subspan(8, 4));
        encodeU32(static_cast<uint32_t>(host.ai_protocol),
                  std::span<uint8_t>(bytes).subspan(12, 4));
        encodeU32(static_cast<uint32_t>(host.ai_addrlen), std::span<uint8_t>(bytes).subspan(16, 4));
        encodeU32(guest.canonicalName, std::span<uint8_t>(bytes).subspan(20, 4));
        encodeU32(guest.address, std::span<uint8_t>(bytes).subspan(24, 4));
        encodeU32(index + 1U < nodes.size() ? nodes[index + 1U].node : 0U,
                  std::span<uint8_t>(bytes).subspan(28, 4));
        status = memory_.write(guest.node, bytes);
        if (!status) {
            rollback();
            return status;
        }
    }

    const uint32_t root = nodes.empty() ? 0U : nodes.front().node;
    std::array<uint8_t, sizeof(uint32_t)> rootBytes{};
    encodeU32(root, rootBytes);
    status = memory_.write(state.r[3], rootBytes);
    if (!status) {
        rollback();
        return status;
    }
    if (root != 0U)
        addrinfoAllocations_.emplace(root, std::move(allocations));
    state.r[0] = 0U;
    return core::Status::ok();
#endif
}

core::Status CAbi32RecipeRuntime::invokeFreeAddrInfo(Arm32State& state) {
    const uint32_t root = state.r[0];
    if (root == 0U)
        return core::Status::ok();
    const auto found = addrinfoAllocations_.find(root);
    if (found == addrinfoAllocations_.end()) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "freeaddrinfo received an unknown guest result");
    }
    core::Status firstFailure = core::Status::ok();
    for (auto it = found->second.rbegin(); it != found->second.rend(); ++it) {
        const auto status = heap_.deallocate(*it);
        if (!status && firstFailure)
            firstFailure = status;
    }
    addrinfoAllocations_.erase(found);
    return firstFailure;
}

core::Status CAbi32RecipeRuntime::invokeGaiStrError(Arm32State& state) {
#if !defined(__APPLE__)
    (void)state;
    return unsupported("netdb-gai-strerror on this host");
#else
    const int32_t code = static_cast<int32_t>(state.r[0]);
    if (const auto cached = gaiStrings_.find(code); cached != gaiStrings_.end()) {
        state.r[0] = cached->second;
        return core::Status::ok();
    }
    const char* hostMessage = ::gai_strerror(code);
    if (hostMessage == nullptr) {
        state.r[0] = 0U;
        return core::Status::ok();
    }
    const std::size_t length = std::strlen(hostMessage);
    if (length >= kMaximumNetworkStringBytes) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "gai_strerror result exceeds safety limit");
    }
    uint32_t guestMessage = 0U;
    auto status = heap_.allocate(length + 1U, guestMessage);
    if (!status)
        return status;
    status = memory_.write(
        guestMessage,
        std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(hostMessage), length + 1U));
    if (!status) {
        (void)heap_.deallocate(guestMessage);
        return status;
    }
    gaiStrings_.emplace(code, guestMessage);
    state.r[0] = guestMessage;
    return core::Status::ok();
#endif
}

core::Status CAbi32RecipeRuntime::invokeSocketCreate(Arm32State& state) {
    int32_t descriptor = -1;
    auto status =
        sockets_.create(static_cast<int32_t>(state.r[0]), static_cast<int32_t>(state.r[1]),
                        static_cast<int32_t>(state.r[2]), descriptor);
    if (!status)
        return status;
    state.r[0] = static_cast<uint32_t>(descriptor);
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeSocketConnect(Arm32State& state) {
    int32_t result = -1;
    auto status =
        sockets_.connect(static_cast<int32_t>(state.r[0]), state.r[1], state.r[2], result);
    if (!status)
        return status;
    state.r[0] = static_cast<uint32_t>(result);
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeSocketSend(Arm32State& state) {
    int32_t result = -1;
    auto status = sockets_.send(static_cast<int32_t>(state.r[0]), state.r[1], state.r[2],
                                static_cast<int32_t>(state.r[3]), result);
    if (!status)
        return status;
    state.r[0] = static_cast<uint32_t>(result);
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeSocketReceive(Arm32State& state) {
    int32_t result = -1;
    auto status = sockets_.receive(static_cast<int32_t>(state.r[0]), state.r[1], state.r[2],
                                   static_cast<int32_t>(state.r[3]), result);
    if (!status)
        return status;
    state.r[0] = static_cast<uint32_t>(result);
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeSocketSetOption(Arm32State& state) {
    std::array<uint8_t, sizeof(uint32_t)> lengthBytes{};
    auto status = memory_.read(state.sp, lengthBytes);
    if (!status)
        return status;
    const uint32_t valueLength = decodeU32(lengthBytes);
    int32_t result = -1;
    status = sockets_.setOption(static_cast<int32_t>(state.r[0]), static_cast<int32_t>(state.r[1]),
                                static_cast<int32_t>(state.r[2]), state.r[3], valueLength, result);
    if (!status)
        return status;
    state.r[0] = static_cast<uint32_t>(result);
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeFdClose(Arm32State& state) {
    const int32_t descriptor = static_cast<int32_t>(state.r[0]);
    if (!sockets_.owns(descriptor))
        return unsupported("fd-close for non-socket descriptor");
    int32_t result = -1;
    auto status = sockets_.close(descriptor, result);
    if (!status)
        return status;
    state.r[0] = static_cast<uint32_t>(result);
    return core::Status::ok();
}

namespace {
float wordFloat(uint32_t word) {
    float value = 0.0f;
    std::memcpy(&value, &word, sizeof(value));
    return value;
}
uint32_t floatWord(float value) {
    uint32_t word = 0;
    std::memcpy(&word, &value, sizeof(word));
    return word;
}
struct GuestRectF {
    float x, y, width, height;
};
core::Status readStackWord(AOT32MemoryArena& memory, uint32_t sp, uint32_t offset, uint32_t& out) {
    std::array<uint8_t, 4> bytes{};
    auto status = memory.read(sp + offset, bytes);
    if (!status)
        return status;
    out = decodeU32(bytes);
    return core::Status::ok();
}
void setFloatReturn(Arm32State& state, float value) {
    const uint32_t word = floatWord(value);
    state.r[0] = word;
    state.ext[0] = word;
}
GuestRectF registerRect(const Arm32State& state) {
    return {wordFloat(state.r[0]), wordFloat(state.r[1]), wordFloat(state.r[2]),
            wordFloat(state.r[3])};
}
} // namespace

core::Status CAbi32RecipeRuntime::invokePthreadMutexLock(Arm32State& state) {
    int32_t result = -1;
    auto status = pthreads_.lockMutex(state.r[0], result);
    if (!status)
        return status;
    state.r[0] = static_cast<uint32_t>(result);
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokePthreadMutexUnlock(Arm32State& state) {
    int32_t result = -1;
    auto status = pthreads_.unlockMutex(state.r[0], result);
    if (!status)
        return status;
    state.r[0] = static_cast<uint32_t>(result);
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeCGRectInset(Arm32State& state) {
    uint32_t heightWord = 0, dxWord = 0, dyWord = 0;
    auto status = readStackWord(memory_, state.sp, 0, heightWord);
    if (!status)
        return status;
    status = readStackWord(memory_, state.sp, 4, dxWord);
    if (!status)
        return status;
    status = readStackWord(memory_, state.sp, 8, dyWord);
    if (!status)
        return status;
    const uint32_t destination = state.r[0];
    GuestRectF rect{wordFloat(state.r[1]), wordFloat(state.r[2]), wordFloat(state.r[3]),
                    wordFloat(heightWord)};
    const float dx = wordFloat(dxWord), dy = wordFloat(dyWord);
    rect.x += dx;
    rect.y += dy;
    rect.width -= 2.0f * dx;
    rect.height -= 2.0f * dy;
    std::array<uint8_t, 16> bytes{};
    const float values[4] = {rect.x, rect.y, rect.width, rect.height};
    std::memcpy(bytes.data(), values, sizeof(values));
    return memory_.write(destination, bytes);
}

core::Status CAbi32RecipeRuntime::invokeCGRectScalar(std::string_view recipe, Arm32State& state) {
    const GuestRectF r = registerRect(state);
    float value = 0.0f;
    if (recipe == "cgrect-scalar-min-x")
        value = std::min(r.x, r.x + r.width);
    else if (recipe == "cgrect-scalar-min-y")
        value = std::min(r.y, r.y + r.height);
    else if (recipe == "cgrect-scalar-max-x")
        value = std::max(r.x, r.x + r.width);
    else if (recipe == "cgrect-scalar-max-y")
        value = std::max(r.y, r.y + r.height);
    else if (recipe == "cgrect-scalar-mid-x")
        value = r.x + r.width * 0.5f;
    else if (recipe == "cgrect-scalar-mid-y")
        value = r.y + r.height * 0.5f;
    else
        return unsupported(recipe);
    setFloatReturn(state, value);
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeCGRectContainsPoint(Arm32State& state) {
    uint32_t pxWord = 0, pyWord = 0;
    auto status = readStackWord(memory_, state.sp, 0, pxWord);
    if (!status)
        return status;
    status = readStackWord(memory_, state.sp, 4, pyWord);
    if (!status)
        return status;
    const GuestRectF r = registerRect(state);
    const float minX = std::min(r.x, r.x + r.width), maxX = std::max(r.x, r.x + r.width);
    const float minY = std::min(r.y, r.y + r.height), maxY = std::max(r.y, r.y + r.height);
    const float px = wordFloat(pxWord), py = wordFloat(pyWord);
    state.r[0] = (px >= minX && px <= maxX && py >= minY && py <= maxY) ? 1U : 0U;
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeCGRectIsEmpty(Arm32State& state) {
    const GuestRectF r = registerRect(state);
    state.r[0] = (r.width <= 0.0f || r.height <= 0.0f) ? 1U : 0U;
    return core::Status::ok();
}

} // namespace mosaic::legacy32
