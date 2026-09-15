#include <CAbi32RecipeRuntime.h>

#include <AOT32MemoryArena.h>
#include <Darwin32Syscall.h>
#include <Legacy32GuestHeap.h>
#include "host/Legacy32HostServices.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <functional>
#include <cstdlib>
#include <limits>
#include <memory>
#include <thread>
#include <ctime>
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
    if (contract.recipe == "printf-buffer-unbounded")
        return invokeUnboundedPrintfBuffer(state, formatter);
    if (contract.recipe == "printf-va-buffer")
        return invokeVaPrintfBuffer(state, formatter);
    if (contract.recipe == "printf-va-buffer-unbounded")
        return invokeVaUnboundedPrintfBuffer(state, formatter);
    if (contract.recipe == "printf-buffer-fortified")
        return invokeFortifiedPrintfBuffer(state, formatter);
    if (contract.recipe == "vfs-chdir")
        return invokeVfsChdir(state);
    if (contract.recipe == "vfs-mkdir")
        return invokeVfsMkdir(state);
    if (contract.recipe == "printf-stdout")
        return invokePrintfStdout(state, formatter);
    if (contract.recipe == "stdio-puts" || contract.recipe == "stdio-putchar")
        return invokeStdoutPrimitive(contract.recipe, state);
    if (contract.recipe.starts_with("guest-heap-"))
        return invokeGuestHeap(contract.recipe, state);
    if (contract.recipe == "guest-memory-copy" || contract.recipe == "guest-memory-move" ||
        contract.recipe == "guest-memory-set" || contract.recipe == "guest-memory-compare" ||
        contract.recipe == "guest-memory-find-byte" || contract.recipe == "guest-memory-pattern16")
        return invokeGuestMemory(contract.recipe, state);
    if (contract.recipe.starts_with("guest-string-"))
        return invokeGuestString(contract.recipe, state);
    if (contract.recipe == "math-f32-unary")
        return invokeMathF32Unary(contract, state);
    if (contract.recipe == "math-f64-unary")
        return invokeMathF64Unary(contract, state);
    if (contract.recipe == "math-f64-binary")
        return invokeMathF64Binary(contract, state);
    if (contract.recipe == "math-f64-ldexp")
        return invokeMathF64Ldexp(state);
    if (contract.recipe == "math-f32-lround")
        return invokeMathF32Lround(state);
    if (contract.recipe == "stdlib-atoi" || contract.recipe == "stdlib-strtol")
        return invokeStdlibParse(contract.recipe, state);
    if (contract.recipe == "scanf-string")
        return invokeScanfString(state);
    if (contract.recipe.starts_with("ctype-"))
        return invokeCType(contract.recipe, state);
    if (contract.recipe == "guest-memory-copy-checked")
        return invokeCheckedMemoryCopy(state);
    if (contract.recipe == "guest-memory-set-checked")
        return invokeCheckedMemorySet(state);
    if (contract.recipe == "time-seconds")
        return invokeTimeSeconds(state);
    if (contract.recipe == "time-wall-clock")
        return invokeTimeOfDay(state);
    if (contract.recipe == "time-calendar-local" || contract.recipe == "time-calendar-utc")
        return invokeCalendarTime(contract.recipe, state);
    if (contract.recipe == "time-calendar-compose")
        return invokeMktime(state);
    if (contract.recipe == "sleep-microseconds")
        return invokeSleepMicroseconds(state);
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
    if (contract.recipe == "errno-location")
        return invokeErrnoLocation(state);
    if (contract.recipe == "errno-string")
        return invokeErrnoString(state);
    if (contract.recipe == "fd-open")
        return invokeFdOpen(state);
    if (contract.recipe == "fd-close")
        return invokeFdClose(state);
    if (contract.recipe.starts_with("dir-"))
        return invokeDirectory(contract.recipe, state);
    if (contract.recipe == "fs-stat-path" || contract.recipe == "fs-stat-fd")
        return invokeFileStat(contract.recipe, state);
    if (contract.recipe.starts_with("pthread-"))
        return invokePthread(contract.recipe, state);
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

core::Status CAbi32RecipeRuntime::invokeUnboundedPrintfBuffer(
    Arm32State& state, const CAbi32VariadicFormatter& formatter) {
    const uint32_t destination = state.r[0];
    std::string format;
    auto status = memory_.readCString(state.r[1], kMaximumFormatBytes, format);
    if (!status) return status;
    std::string output;
    status = formatter(format, state, 2U, false, output);
    if (!status) return status;
    if (output.size() > static_cast<size_t>(std::numeric_limits<int32_t>::max()))
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "sprintf result exceeds ARM32 int range");
    status = memory_.validate(destination, output.size() + 1U, MemoryAccess::Write);
    if (!status) return status;
    std::vector<uint8_t> bytes(output.begin(), output.end());
    bytes.push_back(0U);
    status = memory_.write(destination, bytes);
    if (!status) return status;
    state.r[0] = static_cast<uint32_t>(output.size());
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeVaPrintfBuffer(
    Arm32State& state, const CAbi32VariadicFormatter& formatter) {
    const uint32_t destination = state.r[0];
    const uint32_t capacity = state.r[1];
    const uint32_t vaList = state.r[3];
    if ((vaList & 3U) != 0U)
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "ARM32 va_list is not word aligned");
    std::string format;
    auto status = memory_.readCString(state.r[2], kMaximumFormatBytes, format);
    if (!status) return status;
    Arm32State args = state;
    args.sp = vaList & ~uint32_t{7U};
    const uint32_t firstWord = 4U + ((vaList & 7U) / 4U);
    std::string output;
    status = formatter(format, args, firstWord, false, output);
    if (!status) return status;
    if (output.size() > static_cast<size_t>(std::numeric_limits<int32_t>::max()))
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "vsnprintf result exceeds ARM32 int range");
    if (capacity != 0U) {
        const size_t writable = std::min<size_t>(output.size(), capacity - 1U);
        status = memory_.validate(destination, writable + 1U, MemoryAccess::Write);
        if (!status) return status;
        std::vector<uint8_t> bytes(output.begin(), output.begin() + writable);
        bytes.push_back(0U);
        status = memory_.write(destination, bytes);
        if (!status) return status;
    }
    state.r[0] = static_cast<uint32_t>(output.size());
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeVaUnboundedPrintfBuffer(
    Arm32State& state, const CAbi32VariadicFormatter& formatter) {
    const uint32_t destination = state.r[0];
    const uint32_t vaList = state.r[2];
    if ((vaList & 3U) != 0U)
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "ARM32 va_list is not word aligned");
    std::string format;
    auto status = memory_.readCString(state.r[1], kMaximumFormatBytes, format);
    if (!status) return status;
    Arm32State args = state;
    args.sp = vaList & ~uint32_t{7U};
    const uint32_t firstWord = 4U + ((vaList & 7U) / 4U);
    std::string output;
    status = formatter(format, args, firstWord, false, output);
    if (!status) return status;
    if (output.size() > static_cast<size_t>(std::numeric_limits<int32_t>::max()))
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "vsprintf result exceeds ARM32 int range");
    status = memory_.validate(destination, output.size() + 1U, MemoryAccess::Write);
    if (!status) return status;
    std::vector<uint8_t> bytes(output.begin(), output.end());
    bytes.push_back(0U);
    status = memory_.write(destination, bytes);
    if (!status) return status;
    state.r[0] = static_cast<uint32_t>(output.size());
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeFortifiedPrintfBuffer(
    Arm32State& state, const CAbi32VariadicFormatter& formatter) {
    const uint32_t destination = state.r[0];
    const uint32_t objectSize = state.r[2];
    const uint32_t formatAddress = state.r[3];

    std::string format;
    auto status = memory_.readCString(formatAddress, kMaximumFormatBytes, format);
    if (!status)
        return status;

    std::string output;
    status = formatter(format, state, 4U, false, output);
    if (!status)
        return status;
    if (output.size() > static_cast<std::size_t>(std::numeric_limits<int32_t>::max())) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "fortified printf result exceeds ARM32 int range");
    }
    const uint64_t required = static_cast<uint64_t>(output.size()) + 1U;
    if (objectSize != std::numeric_limits<uint32_t>::max() && required > objectSize) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "fortified printf destination bounds check failed");
    }
    status = memory_.validate(destination, static_cast<size_t>(required), MemoryAccess::Write);
    if (!status)
        return status;
    std::vector<uint8_t> bytes(static_cast<size_t>(required), 0U);
    std::copy(output.begin(), output.end(), bytes.begin());
    status = memory_.write(destination, bytes);
    if (!status)
        return status;
    state.r[0] = static_cast<uint32_t>(static_cast<int32_t>(output.size()));
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeVfsChdir(Arm32State& state) {
    if (files_ == nullptr)
        return unsupported("vfs-chdir requires the guest file service");
    std::string path;
    auto status = memory_.readCString(state.r[0], kMaximumFormatBytes, path);
    if (!status)
        return status;
    int errorNumber = 0;
    status = files_->changeWorkingDirectory(path, errorNumber);
    if (!status)
        return status;
    if (errorNumber != 0) {
        status = setGuestErrno(errorNumber);
        if (!status) return status;
        state.r[0] = std::numeric_limits<uint32_t>::max();
    } else {
        state.r[0] = 0U;
    }
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeVfsMkdir(Arm32State& state) {
    if (files_ == nullptr)
        return unsupported("vfs-mkdir requires the guest file service");
    std::string path;
    auto status = memory_.readCString(state.r[0], kMaximumFormatBytes, path);
    if (!status)
        return status;
    int errorNumber = 0;
    status = files_->makeDirectory(path, state.r[1], errorNumber);
    if (!status)
        return status;
    if (errorNumber != 0) {
        status = setGuestErrno(errorNumber);
        if (!status) return status;
        state.r[0] = std::numeric_limits<uint32_t>::max();
    } else {
        state.r[0] = 0U;
    }
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokePrintfStdout(
    Arm32State& state, const CAbi32VariadicFormatter& formatter) {
    if (files_ == nullptr)
        return unsupported("printf-stdout requires the guest file service");
    std::string format;
    auto status = memory_.readCString(state.r[0], kMaximumFormatBytes, format);
    if (!status)
        return status;
    std::string output;
    status = formatter(format, state, 1U, false, output);
    if (!status)
        return status;
    if (output.size() > static_cast<size_t>(std::numeric_limits<int32_t>::max()))
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "printf-stdout result exceeds ARM32 int range");
    size_t transferred = 0U;
    int errorNumber = 0;
    status = files_->writeFile(1, std::span<const uint8_t>(
        reinterpret_cast<const uint8_t*>(output.data()), output.size()), transferred, errorNumber);
    if (!status)
        return status;
    state.r[0] = errorNumber == 0
        ? static_cast<uint32_t>(static_cast<int32_t>(transferred))
        : std::numeric_limits<uint32_t>::max();
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeStdoutPrimitive(std::string_view recipe,
                                                                Arm32State& state) {
    if (files_ == nullptr)
        return unsupported("stdout primitive requires the guest file service");
    std::string output;
    if (recipe == "stdio-puts") {
        auto status = memory_.readCString(state.r[0], kMaximumFormatBytes, output);
        if (!status) return status;
        output.push_back('\n');
    } else if (recipe == "stdio-putchar") {
        output.push_back(static_cast<char>(state.r[0] & 0xffU));
    } else {
        return unsupported(recipe);
    }
    size_t transferred = 0U;
    int errorNumber = 0;
    auto status = files_->writeFile(1, std::span<const uint8_t>(
        reinterpret_cast<const uint8_t*>(output.data()), output.size()), transferred, errorNumber);
    if (!status) return status;
    if (errorNumber != 0) {
        state.r[0] = std::numeric_limits<uint32_t>::max();
    } else if (recipe == "stdio-putchar") {
        state.r[0] = static_cast<uint8_t>(output.front());
    } else {
        state.r[0] = static_cast<uint32_t>(transferred);
    }
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeGuestHeap(std::string_view recipe, Arm32State& state) {
    if (recipe == "guest-heap-malloc") {
        uint32_t address = 0U;
        auto status = heap_.allocate(state.r[0], address);
        state.r[0] = status ? address : 0U;
        return status;
    }
    if (recipe == "guest-heap-calloc") {
        uint32_t address = 0U;
        auto status = heap_.allocateZeroed(state.r[0], state.r[1], address);
        state.r[0] = status ? address : 0U;
        return status;
    }
    if (recipe == "guest-heap-realloc") {
        uint32_t address = 0U;
        auto status = heap_.reallocate(state.r[0], state.r[1], address);
        state.r[0] = status ? address : 0U;
        return status;
    }
    if (recipe == "guest-heap-free")
        return heap_.deallocate(state.r[0]);
    return unsupported(recipe);
}

core::Status CAbi32RecipeRuntime::invokeGuestMemory(std::string_view recipe, Arm32State& state) {
    const uint32_t destination = state.r[0];
    if (recipe == "guest-memory-find-byte") {
        const uint32_t size = state.r[2];
        auto status = memory_.validate(destination, size, MemoryAccess::Read);
        if (!status) return status;
        const void* found = std::memchr(memory_.base() + destination,
                                       static_cast<int>(state.r[1] & 0xffU), size);
        state.r[0] = found == nullptr ? 0U : destination + static_cast<uint32_t>(
            static_cast<const uint8_t*>(found) - (memory_.base() + destination));
        return core::Status::ok();
    }
    if (recipe == "guest-memory-pattern16") {
        const uint32_t pattern = state.r[1];
        const uint32_t size = state.r[2];
        auto status = memory_.validate(destination, size, MemoryAccess::Write);
        if (!status) return status;
        status = memory_.validate(pattern, 16U, MemoryAccess::Read);
        if (!status) return status;
        std::array<uint8_t, 16> bytes{};
        status = memory_.read(pattern, bytes);
        if (!status) return status;
        for (uint32_t offset = 0U; offset < size; ++offset)
            memory_.base()[destination + offset] = bytes[offset & 15U];
        return core::Status::ok();
    }
    if (recipe == "guest-memory-set") {
        const uint32_t size = state.r[2];
        auto status = memory_.validate(destination, size, MemoryAccess::Write);
        if (!status) return status;
        std::memset(memory_.base() + destination, static_cast<int>(state.r[1] & 0xffU), size);
        state.r[0] = destination;
        return core::Status::ok();
    }
    const uint32_t source = state.r[1];
    const uint32_t size = state.r[2];
    auto status = memory_.validate(source, size, MemoryAccess::Read);
    if (!status) return status;
    if (recipe == "guest-memory-compare") {
        status = memory_.validate(destination, size, MemoryAccess::Read);
        if (!status) return status;
        state.r[0] = static_cast<uint32_t>(std::memcmp(memory_.base() + destination,
                                                       memory_.base() + source, size));
        return core::Status::ok();
    }
    status = memory_.validate(destination, size, MemoryAccess::Write);
    if (!status) return status;
    if (recipe == "guest-memory-copy")
        std::memcpy(memory_.base() + destination, memory_.base() + source, size);
    else if (recipe == "guest-memory-move")
        std::memmove(memory_.base() + destination, memory_.base() + source, size);
    else
        return unsupported(recipe);
    state.r[0] = destination;
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeGuestString(std::string_view recipe, Arm32State& state) {
    if (recipe == "guest-string-tokenize") {
        std::string delimiters;
        auto status = memory_.readCString(state.r[1], kMaximumFormatBytes, delimiters);
        if (!status) return status;
        uint32_t cursor = state.r[0] != 0U ? state.r[0] : strtokNext_;
        if (cursor == 0U) {
            state.r[0] = 0U;
            return core::Status::ok();
        }
        std::string input;
        status = memory_.readCString(cursor, kMaximumFormatBytes, input);
        if (!status) return status;
        const auto isDelimiter = [&](char value) {
            return delimiters.find(value) != std::string::npos;
        };
        size_t begin = 0U;
        while (begin < input.size() && isDelimiter(input[begin])) ++begin;
        if (begin == input.size()) {
            strtokNext_ = 0U;
            state.r[0] = 0U;
            return core::Status::ok();
        }
        size_t finish = begin;
        while (finish < input.size() && !isDelimiter(input[finish])) ++finish;
        const uint32_t token = cursor + static_cast<uint32_t>(begin);
        if (finish < input.size()) {
            const uint8_t zero = 0U;
            status = memory_.write(cursor + static_cast<uint32_t>(finish),
                                   std::span<const uint8_t>(&zero, 1U));
            if (!status) return status;
            strtokNext_ = cursor + static_cast<uint32_t>(finish + 1U);
        } else {
            strtokNext_ = 0U;
        }
        state.r[0] = token;
        return core::Status::ok();
    }

    std::string lhs;
    auto status = memory_.readCString(state.r[0], kMaximumFormatBytes, lhs);
    if (!status) return status;
    if (recipe == "guest-string-length") {
        state.r[0] = static_cast<uint32_t>(lhs.size());
        return core::Status::ok();
    }
    if (recipe == "guest-string-find-char" || recipe == "guest-string-rfind-char") {
        const char needle = static_cast<char>(state.r[1] & 0xffU);
        const auto position = recipe == "guest-string-find-char" ? lhs.find(needle) : lhs.rfind(needle);
        state.r[0] = position == std::string::npos ? 0U : state.r[0] + static_cast<uint32_t>(position);
        return core::Status::ok();
    }

    const uint32_t destination = state.r[0];
    std::string rhs;
    status = memory_.readCString(state.r[1], kMaximumFormatBytes, rhs);
    if (!status) return status;
    if (recipe == "guest-string-compare" || recipe == "guest-string-ncompare") {
        const size_t count = recipe == "guest-string-ncompare"
            ? static_cast<size_t>(state.r[2]) : std::max(lhs.size(), rhs.size()) + 1U;
        state.r[0] = static_cast<uint32_t>(std::strncmp(lhs.c_str(), rhs.c_str(), count));
        return core::Status::ok();
    }
    if (recipe == "guest-string-find-substring") {
        const auto position = lhs.find(rhs);
        state.r[0] = position == std::string::npos ? 0U : destination + static_cast<uint32_t>(position);
        return core::Status::ok();
    }
    if (recipe == "guest-string-span") {
        state.r[0] = static_cast<uint32_t>(lhs.find_first_not_of(rhs));
        if (state.r[0] == static_cast<uint32_t>(std::string::npos))
            state.r[0] = static_cast<uint32_t>(lhs.size());
        return core::Status::ok();
    }
    if (recipe == "guest-string-concat") {
        lhs += rhs;
        std::vector<uint8_t> bytes(lhs.begin(), lhs.end());
        bytes.push_back(0U);
        status = memory_.validate(destination, bytes.size(), MemoryAccess::Write);
        if (!status) return status;
        status = memory_.write(destination, bytes);
        if (!status) return status;
        state.r[0] = destination;
        return core::Status::ok();
    }
    if (recipe == "guest-string-copy") {
        std::vector<uint8_t> bytes(rhs.begin(), rhs.end());
        bytes.push_back(0U);
        status = memory_.validate(destination, bytes.size(), MemoryAccess::Write);
        if (!status) return status;
        status = memory_.write(destination, bytes);
        if (!status) return status;
        state.r[0] = destination;
        return core::Status::ok();
    }
    if (recipe == "guest-string-ncopy") {
        const size_t count = static_cast<size_t>(state.r[2]);
        if (count > kMaximumFormatBytes)
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "strncpy count exceeds Legacy32 safety limit");
        std::vector<uint8_t> bytes(count, 0U);
        const size_t copied = std::min(count, rhs.size());
        std::copy_n(reinterpret_cast<const uint8_t*>(rhs.data()), copied, bytes.begin());
        status = memory_.validate(destination, bytes.size(), MemoryAccess::Write);
        if (!status) return status;
        if (!bytes.empty()) {
            status = memory_.write(destination, bytes);
            if (!status) return status;
        }
        state.r[0] = destination;
        return core::Status::ok();
    }
    return unsupported(recipe);
}

core::Status CAbi32RecipeRuntime::invokeMathF32Unary(const CAbi32Record& contract,
                                                     Arm32State& state) {
    float input = 0.0f;
    std::memcpy(&input, &state.ext[0], sizeof(input));
    std::string_view symbol = contract.symbol;
    while (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1U);
    float output = input;
    if (symbol == "cosf") output = std::cos(input);
    else if (symbol == "sinf") output = std::sin(input);
    else if (symbol == "atanf") output = std::atan(input);
    else if (symbol == "floorf") output = std::floor(input);
    else if (symbol == "ceilf") output = std::ceil(input);
    else if (symbol == "roundf") output = std::round(input);
    else return unsupported("math-f32-unary symbol is unknown");
    std::memcpy(&state.ext[0], &output, sizeof(output));
    std::memcpy(&state.r[0], &output, sizeof(output));
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeMathF64Unary(const CAbi32Record& contract,
                                                     Arm32State& state) {
    uint64_t rawInput = static_cast<uint64_t>(state.ext[0]) |
                        (static_cast<uint64_t>(state.ext[1]) << 32U);
    double input = 0.0;
    std::memcpy(&input, &rawInput, sizeof(input));
    std::string_view symbol = contract.symbol;
    while (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1U);
    double output = input;
    if (symbol == "asin") output = std::asin(input);
    else if (symbol == "atan") output = std::atan(input);
    else if (symbol == "ceil") output = std::ceil(input);
    else if (symbol == "cos") output = std::cos(input);
    else if (symbol == "exp") output = std::exp(input);
    else if (symbol == "exp2") output = std::exp2(input);
    else if (symbol == "floor") output = std::floor(input);
    else if (symbol == "log") output = std::log(input);
    else if (symbol == "log10") output = std::log10(input);
    else if (symbol == "logb") output = std::logb(input);
    else if (symbol == "sin") output = std::sin(input);
    else if (symbol == "tan") output = std::tan(input);
    else return unsupported("math-f64-unary symbol is unknown");
    uint64_t rawOutput = 0U;
    std::memcpy(&rawOutput, &output, sizeof(output));
    state.ext[0] = static_cast<uint32_t>(rawOutput);
    state.ext[1] = static_cast<uint32_t>(rawOutput >> 32U);
    state.r[0] = state.ext[0];
    state.r[1] = state.ext[1];
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeMathF64Binary(const CAbi32Record& contract,
                                                      Arm32State& state) {
    const uint64_t rawLeft = static_cast<uint64_t>(state.ext[0]) |
                             (static_cast<uint64_t>(state.ext[1]) << 32U);
    const uint64_t rawRight = static_cast<uint64_t>(state.ext[2]) |
                              (static_cast<uint64_t>(state.ext[3]) << 32U);
    double left = 0.0, right = 0.0;
    std::memcpy(&left, &rawLeft, sizeof(left));
    std::memcpy(&right, &rawRight, sizeof(right));
    std::string_view symbol = contract.symbol;
    while (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1U);
    double output = 0.0;
    if (symbol == "atan2") output = std::atan2(left, right);
    else if (symbol == "fmod") output = std::fmod(left, right);
    else if (symbol == "pow") output = std::pow(left, right);
    else return unsupported("math-f64-binary symbol is unknown");
    uint64_t rawOutput = 0U;
    std::memcpy(&rawOutput, &output, sizeof(output));
    state.ext[0] = static_cast<uint32_t>(rawOutput);
    state.ext[1] = static_cast<uint32_t>(rawOutput >> 32U);
    state.r[0] = state.ext[0];
    state.r[1] = state.ext[1];
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeMathF64Ldexp(Arm32State& state) {
    const uint64_t rawInput = static_cast<uint64_t>(state.ext[0]) |
                              (static_cast<uint64_t>(state.ext[1]) << 32U);
    double input = 0.0;
    std::memcpy(&input, &rawInput, sizeof(input));
    const double output = std::ldexp(input, static_cast<int32_t>(state.r[0]));
    uint64_t rawOutput = 0U;
    std::memcpy(&rawOutput, &output, sizeof(output));
    state.ext[0] = static_cast<uint32_t>(rawOutput);
    state.ext[1] = static_cast<uint32_t>(rawOutput >> 32U);
    state.r[0] = state.ext[0];
    state.r[1] = state.ext[1];
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeMathF32Lround(Arm32State& state) {
    float input = 0.0f;
    std::memcpy(&input, &state.ext[0], sizeof(input));
    const long result = std::lround(input);
    state.r[0] = static_cast<uint32_t>(static_cast<int32_t>(result));
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeStdlibParse(std::string_view recipe,
                                                            Arm32State& state) {
    const uint32_t sourceAddress = state.r[0];
    std::string text;
    auto status = memory_.readCString(sourceAddress, kMaximumFormatBytes, text);
    if (!status) return status;
    char* end = nullptr;
    if (recipe == "stdlib-atoi") {
        const long long parsed = std::strtoll(text.c_str(), &end, 10);
        const auto clamped = std::clamp<long long>(parsed,
            std::numeric_limits<int32_t>::min(), std::numeric_limits<int32_t>::max());
        state.r[0] = static_cast<uint32_t>(static_cast<int32_t>(clamped));
        return core::Status::ok();
    }
    if (recipe == "stdlib-strtol") {
        const int base = static_cast<int32_t>(state.r[2]);
        const long long parsed = std::strtoll(text.c_str(), &end, base);
        if (state.r[1] != 0U) {
            const uint32_t consumed = static_cast<uint32_t>(end - text.c_str());
            const uint32_t guestEnd = sourceAddress + consumed;
            std::array<uint8_t, 4> bytes{
                static_cast<uint8_t>(guestEnd), static_cast<uint8_t>(guestEnd >> 8U),
                static_cast<uint8_t>(guestEnd >> 16U), static_cast<uint8_t>(guestEnd >> 24U)};
            status = memory_.write(state.r[1], bytes);
            if (!status) return status;
        }
        const auto clamped = std::clamp<long long>(parsed,
            std::numeric_limits<int32_t>::min(), std::numeric_limits<int32_t>::max());
        state.r[0] = static_cast<uint32_t>(static_cast<int32_t>(clamped));
        return core::Status::ok();
    }
    return unsupported(recipe);
}

core::Status CAbi32RecipeRuntime::invokeScanfString(Arm32State& state) {
    std::string input;
    auto status = memory_.readCString(state.r[0], kMaximumFormatBytes, input);
    if (!status) return status;
    std::string format;
    status = memory_.readCString(state.r[1], kMaximumFormatBytes, format);
    if (!status) return status;

    uint32_t argumentWord = 2U;
    auto nextPointer = [&](uint32_t& pointer) -> core::Status {
        if (argumentWord < 4U) {
            pointer = state.registerValue(argumentWord++);
            return core::Status::ok();
        }
        const uint32_t stackAddress = state.sp + (argumentWord - 4U) * sizeof(uint32_t);
        std::array<uint8_t, 4> bytes{};
        auto readStatus = memory_.read(stackAddress, bytes);
        if (!readStatus) return readStatus;
        pointer = decodeU32(bytes);
        ++argumentWord;
        return core::Status::ok();
    };
    auto writeInteger = [&](uint32_t address, uint64_t value, size_t size) -> core::Status {
        if (address == 0U) {
            return core::Status::error(core::StatusCode::InvalidArgument,
                                       "scanf-string received a null destination");
        }
        auto writeStatus = memory_.validate(address, size, MemoryAccess::Write);
        if (!writeStatus) return writeStatus;
        std::array<uint8_t, 8> bytes{};
        for (size_t index = 0; index < size; ++index)
            bytes[index] = static_cast<uint8_t>(value >> (index * 8U));
        return memory_.write(address, std::span<const uint8_t>(bytes.data(), size));
    };
    auto integerSize = [](std::string_view length) -> size_t {
        if (length == "hh") return 1U;
        if (length == "h") return 2U;
        if (length == "ll" || length == "j") return 8U;
        // ARMv7 Darwin long, size_t and ptrdiff_t are 32-bit.
        return 4U;
    };

    size_t inputIndex = 0U;
    size_t formatIndex = 0U;
    int32_t assignments = 0;
    bool inputFailure = false;
    while (formatIndex < format.size()) {
        const unsigned char formatByte = static_cast<unsigned char>(format[formatIndex]);
        if (std::isspace(formatByte)) {
            while (formatIndex < format.size() &&
                   std::isspace(static_cast<unsigned char>(format[formatIndex]))) ++formatIndex;
            while (inputIndex < input.size() &&
                   std::isspace(static_cast<unsigned char>(input[inputIndex]))) ++inputIndex;
            continue;
        }
        if (format[formatIndex] != '%') {
            if (inputIndex >= input.size()) { inputFailure = true; break; }
            if (input[inputIndex] != format[formatIndex]) break;
            ++inputIndex;
            ++formatIndex;
            continue;
        }
        ++formatIndex;
        if (formatIndex < format.size() && format[formatIndex] == '%') {
            if (inputIndex >= input.size()) { inputFailure = true; break; }
            if (input[inputIndex] != '%') break;
            ++inputIndex;
            ++formatIndex;
            continue;
        }

        bool suppress = false;
        if (formatIndex < format.size() && format[formatIndex] == '*') {
            suppress = true;
            ++formatIndex;
        }
        size_t width = 0U;
        while (formatIndex < format.size() &&
               std::isdigit(static_cast<unsigned char>(format[formatIndex]))) {
            const unsigned digit = static_cast<unsigned>(format[formatIndex++] - '0');
            if (width > (kMaximumFormatBytes - digit) / 10U)
                width = kMaximumFormatBytes;
            else
                width = width * 10U + digit;
        }
        std::string length;
        if (formatIndex < format.size() &&
            std::string_view("hljztL").find(format[formatIndex]) != std::string_view::npos) {
            length.push_back(format[formatIndex++]);
            if (formatIndex < format.size() &&
                ((length == "h" && format[formatIndex] == 'h') ||
                 (length == "l" && format[formatIndex] == 'l'))) {
                length.push_back(format[formatIndex++]);
            }
        }
        if (formatIndex >= format.size()) {
            return core::Status::error(core::StatusCode::InvalidArgument,
                                       "scanf-string format ends inside conversion");
        }
        const char conversion = format[formatIndex++];
        if (conversion != 'c' && conversion != '[' && conversion != 'n') {
            while (inputIndex < input.size() &&
                   std::isspace(static_cast<unsigned char>(input[inputIndex]))) ++inputIndex;
        }

        uint32_t destination = 0U;
        if (!suppress) {
            status = nextPointer(destination);
            if (!status) return status;
        }
        const size_t remaining = input.size() - inputIndex;
        const size_t limit = width == 0U ? remaining : std::min(width, remaining);

        if (conversion == 'n') {
            if (!suppress) {
                status = writeInteger(destination, inputIndex, integerSize(length));
                if (!status) return status;
            }
            continue;
        }
        if (conversion == 'c') {
            const size_t count = width == 0U ? 1U : width;
            if (remaining < count) { inputFailure = true; break; }
            if (!suppress) {
                status = memory_.validate(destination, count, MemoryAccess::Write);
                if (!status) return status;
                status = memory_.write(destination, std::span<const uint8_t>(
                    reinterpret_cast<const uint8_t*>(input.data() + inputIndex), count));
                if (!status) return status;
                ++assignments;
            }
            inputIndex += count;
            continue;
        }
        if (conversion == 's') {
            size_t count = 0U;
            while (count < limit &&
                   !std::isspace(static_cast<unsigned char>(input[inputIndex + count]))) ++count;
            if (count == 0U) { inputFailure = remaining == 0U; break; }
            if (!suppress) {
                status = memory_.validate(destination, count + 1U, MemoryAccess::Write);
                if (!status) return status;
                std::vector<uint8_t> bytes(count + 1U, 0U);
                std::memcpy(bytes.data(), input.data() + inputIndex, count);
                status = memory_.write(destination, bytes);
                if (!status) return status;
                ++assignments;
            }
            inputIndex += count;
            continue;
        }
        if (conversion == '[') {
            bool invert = false;
            if (formatIndex < format.size() && format[formatIndex] == '^') {
                invert = true;
                ++formatIndex;
            }
            std::array<bool, 256> accepted{};
            bool first = true;
            unsigned char previous = 0U;
            if (formatIndex < format.size() && format[formatIndex] == ']') {
                accepted[static_cast<unsigned char>(']')] = true;
                previous = static_cast<unsigned char>(']');
                ++formatIndex;
                first = false;
            }
            while (formatIndex < format.size() && format[formatIndex] != ']') {
                const unsigned char current = static_cast<unsigned char>(format[formatIndex++]);
                if (current == '-' && !first && formatIndex < format.size() &&
                    format[formatIndex] != ']') {
                    const unsigned char end = static_cast<unsigned char>(format[formatIndex++]);
                    if (previous <= end) {
                        for (unsigned value = previous; value <= end; ++value)
                            accepted[value] = true;
                    }
                    previous = end;
                    continue;
                }
                accepted[current] = true;
                previous = current;
                first = false;
            }
            if (formatIndex >= format.size() || format[formatIndex] != ']') {
                return core::Status::error(core::StatusCode::InvalidArgument,
                                           "scanf-string has an unterminated scanset");
            }
            ++formatIndex;
            size_t count = 0U;
            while (count < limit) {
                const bool member = accepted[static_cast<unsigned char>(input[inputIndex + count])];
                if (member == invert) break;
                ++count;
            }
            if (count == 0U) { inputFailure = remaining == 0U; break; }
            if (!suppress) {
                status = memory_.validate(destination, count + 1U, MemoryAccess::Write);
                if (!status) return status;
                std::vector<uint8_t> bytes(count + 1U, 0U);
                std::memcpy(bytes.data(), input.data() + inputIndex, count);
                status = memory_.write(destination, bytes);
                if (!status) return status;
                ++assignments;
            }
            inputIndex += count;
            continue;
        }

        if (limit == 0U) { inputFailure = true; break; }
        const std::string field = input.substr(inputIndex, limit);
        char* end = nullptr;
        size_t consumed = 0U;
        if (std::string_view("diuoxXp").find(conversion) != std::string_view::npos) {
            int base = 10;
            const bool signedValue = conversion == 'd' || conversion == 'i';
            if (conversion == 'i') base = 0;
            else if (conversion == 'o') base = 8;
            else if (conversion == 'x' || conversion == 'X' || conversion == 'p') base = 16;
            uint64_t value = 0U;
            if (signedValue) {
                const long long parsed = std::strtoll(field.c_str(), &end, base);
                value = static_cast<uint64_t>(parsed);
            } else {
                value = std::strtoull(field.c_str(), &end, base);
            }
            consumed = end != nullptr ? static_cast<size_t>(end - field.c_str()) : 0U;
            if (consumed == 0U) break;
            if (!suppress) {
                const size_t size = conversion == 'p' ? 4U : integerSize(length);
                status = writeInteger(destination, value, size);
                if (!status) return status;
                ++assignments;
            }
        } else if (std::string_view("fFeEgGaA").find(conversion) != std::string_view::npos) {
            const double parsed = std::strtod(field.c_str(), &end);
            consumed = end != nullptr ? static_cast<size_t>(end - field.c_str()) : 0U;
            if (consumed == 0U) break;
            if (!suppress) {
                if (length == "l") {
                    uint64_t raw = 0U;
                    std::memcpy(&raw, &parsed, sizeof(raw));
                    status = writeInteger(destination, raw, sizeof(raw));
                } else if (length == "L") {
                    return unsupported("scanf-string long double conversion");
                } else {
                    const float value = static_cast<float>(parsed);
                    uint32_t raw = 0U;
                    std::memcpy(&raw, &value, sizeof(raw));
                    status = writeInteger(destination, raw, sizeof(raw));
                }
                if (!status) return status;
                ++assignments;
            }
        } else {
            return unsupported(std::string("scanf-string conversion: ") + conversion);
        }
        inputIndex += consumed;
    }

    state.r[0] = assignments == 0 && inputFailure
        ? std::numeric_limits<uint32_t>::max()
        : static_cast<uint32_t>(assignments);
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeCType(std::string_view recipe, Arm32State& state) {
    const int32_t rune = static_cast<int32_t>(state.r[0]);
    if (recipe == "ctype-tolower" || recipe == "ctype-toupper") {
        if (rune < 0 || rune > 0xff) {
            state.r[0] = static_cast<uint32_t>(rune);
            return core::Status::ok();
        }
        const unsigned char value = static_cast<unsigned char>(rune);
        const int converted = recipe == "ctype-tolower" ? std::tolower(value) : std::toupper(value);
        state.r[0] = static_cast<uint32_t>(converted);
        return core::Status::ok();
    }
    if (recipe == "ctype-maskrune") {
        if (rune < 0 || rune > 0xff) {
            state.r[0] = 0U;
            return core::Status::ok();
        }
        const unsigned char value = static_cast<unsigned char>(rune);
        uint32_t mask = 0U;
        if (std::isalpha(value)) mask |= 0x00000100U;
        if (std::iscntrl(value)) mask |= 0x00000200U;
        if (std::isdigit(value)) mask |= 0x00000400U;
        if (std::isgraph(value)) mask |= 0x00000800U;
        if (std::islower(value)) mask |= 0x00001000U;
        if (std::ispunct(value)) mask |= 0x00002000U;
        if (std::isspace(value)) mask |= 0x00004000U;
        if (std::isupper(value)) mask |= 0x00008000U;
        if (std::isxdigit(value)) mask |= 0x00010000U;
        if (std::isblank(value)) mask |= 0x00020000U;
        if (std::isprint(value)) mask |= 0x00040000U;
        state.r[0] = mask & state.r[1];
        return core::Status::ok();
    }
    return unsupported(recipe);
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

core::Status CAbi32RecipeRuntime::invokeSleepMicroseconds(Arm32State& state) {
    // usleep is an observable scheduling boundary for many legacy games. Keep
    // the delay bounded to the API's historical sub-second use case so a guest
    // cannot stall Mosaic indefinitely through an accidental/corrupt argument.
    constexpr uint32_t kMaximumSleepMicros = 999999U;
    const uint32_t delay = std::min(state.r[0], kMaximumSleepMicros);
    if (delay != 0U)
        std::this_thread::sleep_for(std::chrono::microseconds(delay));
    state.r[0] = 0U;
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


core::Status CAbi32RecipeRuntime::invokeTimeOfDay(Arm32State& state) {
    // Darwin ARMv7 timeval is two signed 32-bit words: tv_sec, tv_usec.
    constexpr size_t kGuestTimevalBytes = 8U;
    if (state.r[0] != 0U) {
        const auto now = std::chrono::system_clock::now();
        const auto micros = std::chrono::duration_cast<std::chrono::microseconds>(
            now.time_since_epoch()).count();
        const int64_t seconds = micros / 1000000LL;
        const int64_t useconds = micros % 1000000LL;
        if (seconds < std::numeric_limits<int32_t>::min() ||
            seconds > std::numeric_limits<int32_t>::max()) {
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "ARM32 timeval cannot represent host wall-clock time");
        }
        std::array<uint8_t, kGuestTimevalBytes> guest{};
        encodeU32(static_cast<uint32_t>(static_cast<int32_t>(seconds)),
                  std::span<uint8_t>(guest).subspan(0U, 4U));
        encodeU32(static_cast<uint32_t>(static_cast<int32_t>(useconds)),
                  std::span<uint8_t>(guest).subspan(4U, 4U));
        auto status = memory_.write(state.r[0], guest);
        if (!status) return status;
    }
    // The timezone argument is obsolete on Darwin. Preserve the API contract by
    // zeroing the historical two-int struct when a guest still supplies it.
    if (state.r[1] != 0U) {
        std::array<uint8_t, 8> timezone{};
        auto status = memory_.write(state.r[1], timezone);
        if (!status) return status;
    }
    state.r[0] = 0U;
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::writeCalendarTm(const std::tm& converted, bool utc,
                                                   uint32_t destination) {
    if (destination == 0U)
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "ARM32 struct tm destination is null");
    if (calendarZoneAddress_ == 0U) {
        auto status = heap_.allocateZeroed(1U, 128U, calendarZoneAddress_);
        if (!status) return status;
    }
    std::array<uint8_t, 44> guest{};
    const std::array<int32_t, 9> fields{{
        converted.tm_sec, converted.tm_min, converted.tm_hour, converted.tm_mday,
        converted.tm_mon, converted.tm_year, converted.tm_wday, converted.tm_yday,
        converted.tm_isdst}};
    for (size_t index = 0; index < fields.size(); ++index)
        encodeU32(static_cast<uint32_t>(fields[index]),
                  std::span<uint8_t>(guest).subspan(index * 4U, 4U));
    int32_t gmtoff = 0;
    const char* zone = utc ? "UTC" : "";
#if defined(__APPLE__) || defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
    gmtoff = utc ? 0 : static_cast<int32_t>(converted.tm_gmtoff);
    if (!utc && converted.tm_zone != nullptr) zone = converted.tm_zone;
#endif
    encodeU32(static_cast<uint32_t>(gmtoff), std::span<uint8_t>(guest).subspan(36U, 4U));
    encodeU32(calendarZoneAddress_, std::span<uint8_t>(guest).subspan(40U, 4U));
    const size_t zoneLength = std::min<size_t>(std::strlen(zone), 127U);
    std::array<uint8_t, 128> zoneBytes{};
    std::memcpy(zoneBytes.data(), zone, zoneLength);
    auto status = memory_.write(calendarZoneAddress_, zoneBytes);
    if (!status) return status;
    return memory_.write(destination, guest);
}

core::Status CAbi32RecipeRuntime::invokeCalendarTime(std::string_view recipe, Arm32State& state) {
    if (state.r[0] == 0U) {
        state.r[0] = 0U;
        return core::Status::ok();
    }
    std::array<uint8_t, 4> inputBytes{};
    auto status = memory_.read(state.r[0], inputBytes);
    if (!status) return status;
    const int32_t guestSeconds = static_cast<int32_t>(decodeU32(inputBytes));
    const std::time_t hostSeconds = static_cast<std::time_t>(guestSeconds);
    std::tm converted{};
    const bool utc = recipe == "time-calendar-utc";
#if defined(_WIN32)
    const errno_t conversion = utc ? _gmtime64_s(&converted, &hostSeconds)
                                   : _localtime64_s(&converted, &hostSeconds);
    if (conversion != 0) { state.r[0] = 0U; return core::Status::ok(); }
#else
    std::tm* conversion = utc ? ::gmtime_r(&hostSeconds, &converted)
                              : ::localtime_r(&hostSeconds, &converted);
    if (conversion == nullptr) { state.r[0] = 0U; return core::Status::ok(); }
#endif
    if (calendarTmAddress_ == 0U) {
        status = heap_.allocateZeroed(1U, 44U, calendarTmAddress_);
        if (!status) return status;
    }
    status = writeCalendarTm(converted, utc, calendarTmAddress_);
    if (!status) return status;
    state.r[0] = calendarTmAddress_;
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeMktime(Arm32State& state) {
    if (state.r[0] == 0U) {
        state.r[0] = std::numeric_limits<uint32_t>::max();
        return core::Status::ok();
    }
    std::array<uint8_t, 44> guest{};
    auto status = memory_.read(state.r[0], guest);
    if (!status) return status;
    auto field = [&](size_t index) -> int32_t {
        return static_cast<int32_t>(decodeU32(std::span<const uint8_t>(guest).subspan(index * 4U, 4U)));
    };
    std::tm converted{};
    converted.tm_sec = field(0U);
    converted.tm_min = field(1U);
    converted.tm_hour = field(2U);
    converted.tm_mday = field(3U);
    converted.tm_mon = field(4U);
    converted.tm_year = field(5U);
    converted.tm_wday = field(6U);
    converted.tm_yday = field(7U);
    converted.tm_isdst = field(8U);
    const std::time_t result = std::mktime(&converted);
    if (result < static_cast<std::time_t>(std::numeric_limits<int32_t>::min()) ||
        result > static_cast<std::time_t>(std::numeric_limits<int32_t>::max())) {
        state.r[0] = std::numeric_limits<uint32_t>::max();
        return core::Status::ok();
    }
    status = writeCalendarTm(converted, false, state.r[0]);
    if (!status) return status;
    state.r[0] = static_cast<uint32_t>(static_cast<int32_t>(result));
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
    if (recipe == "compiler-udiv-u64" || recipe == "compiler-div-i64" ||
        recipe == "compiler-umod-u64" || recipe == "compiler-mod-i64") {
        const uint64_t lhsBits =
            static_cast<uint64_t>(state.r[0]) | (static_cast<uint64_t>(state.r[1]) << 32U);
        const uint64_t rhsBits =
            static_cast<uint64_t>(state.r[2]) | (static_cast<uint64_t>(state.r[3]) << 32U);
        if (rhsBits == 0U) {
            return core::Status::error(core::StatusCode::InvalidArgument,
                                       "compiler integer division by zero");
        }
        if (recipe == "compiler-udiv-u64" || recipe == "compiler-umod-u64") {
            writeU64(recipe == "compiler-udiv-u64" ? lhsBits / rhsBits : lhsBits % rhsBits);
            return core::Status::ok();
        }
        const int64_t lhs = static_cast<int64_t>(lhsBits);
        const int64_t rhs = static_cast<int64_t>(rhsBits);
        if (lhs == std::numeric_limits<int64_t>::min() && rhs == -1) {
            if (recipe == "compiler-mod-i64") {
                writeU64(0U);
                return core::Status::ok();
            }
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "compiler signed 64-bit division overflows");
        }
        const int64_t result = recipe == "compiler-mod-i64" ? lhs % rhs : lhs / rhs;
        writeU64(static_cast<uint64_t>(result));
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
    else if (recipe == "compiler-div-i32" || recipe == "compiler-mod-i32") {
        const int32_t signedLhs = static_cast<int32_t>(lhs);
        const int32_t signedRhs = static_cast<int32_t>(rhs);
        if (signedLhs == std::numeric_limits<int32_t>::min() && signedRhs == -1) {
            if (recipe == "compiler-mod-i32") {
                state.r[0] = 0U;
                return core::Status::ok();
            }
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "compiler signed 32-bit division overflows");
        }
        state.r[0] = static_cast<uint32_t>(
            recipe == "compiler-mod-i32" ? signedLhs % signedRhs : signedLhs / signedRhs);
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

core::Status CAbi32RecipeRuntime::setGuestErrno(int errorNumber) {
    if (errnoAddress_ == 0U) {
        auto status = heap_.allocateZeroed(1U, sizeof(uint32_t), errnoAddress_);
        if (!status) return status;
    }
    std::array<uint8_t, 4> bytes{};
    encodeU32(static_cast<uint32_t>(errorNumber), bytes);
    return memory_.write(errnoAddress_, bytes);
}

core::Status CAbi32RecipeRuntime::invokeErrnoLocation(Arm32State& state) {
    auto status = setGuestErrno(errnoAddress_ == 0U ? 0 : [&] {
        std::array<uint8_t, 4> bytes{};
        if (!memory_.read(errnoAddress_, bytes)) return 0;
        return static_cast<int>(decodeU32(bytes));
    }());
    if (!status) return status;
    state.r[0] = errnoAddress_;
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeErrnoString(Arm32State& state) {
    const int32_t errorNumber = static_cast<int32_t>(state.r[0]);
    if (const auto found = errnoStrings_.find(errorNumber); found != errnoStrings_.end()) {
        state.r[0] = found->second;
        return core::Status::ok();
    }
    const char* hostText = std::strerror(errorNumber);
    const std::string text = hostText != nullptr ? hostText : "Unknown error";
    uint32_t address = 0U;
    auto status = heap_.allocate(text.size() + 1U, address);
    if (!status) return status;
    std::vector<uint8_t> bytes(text.begin(), text.end());
    bytes.push_back(0U);
    status = memory_.write(address, bytes);
    if (!status) return status;
    errnoStrings_.emplace(errorNumber, address);
    state.r[0] = address;
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeFdOpen(Arm32State& state) {
    if (files_ == nullptr)
        return unsupported("fd-open requires the guest file service");
    std::string path;
    auto status = memory_.readCString(state.r[0], kMaximumFormatBytes, path);
    if (!status) return status;
    int guestFd = -1;
    int errorNumber = 0;
    status = files_->openFile(path, state.r[1], state.r[2], guestFd, errorNumber);
    if (!status) return status;
    if (errorNumber != 0) {
        status = setGuestErrno(errorNumber);
        if (!status) return status;
        state.r[0] = std::numeric_limits<uint32_t>::max();
    } else {
        state.r[0] = static_cast<uint32_t>(guestFd);
    }
    return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeFdClose(Arm32State& state) {
    const int32_t descriptor = static_cast<int32_t>(state.r[0]);
    if (sockets_.owns(descriptor)) {
        int32_t result = -1;
        auto status = sockets_.close(descriptor, result);
        if (!status) return status;
        state.r[0] = static_cast<uint32_t>(result);
        return core::Status::ok();
    }
    if (files_ == nullptr)
        return unsupported("fd-close requires the guest file service");
    int errorNumber = 0;
    auto status = files_->closeFile(descriptor, errorNumber);
    if (!status) return status;
    if (errorNumber != 0) {
        status = setGuestErrno(errorNumber);
        if (!status) return status;
        state.r[0] = std::numeric_limits<uint32_t>::max();
    } else {
        state.r[0] = 0U;
    }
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

core::Status CAbi32RecipeRuntime::invokeDirectory(std::string_view recipe, Arm32State& state) {
    if (files_ == nullptr) return unsupported(recipe);
    if (recipe == "dir-open") {
        std::string path;
        auto status = memory_.readCString(state.r[0], 4096U, path); if (!status) return status;
        auto host = files_->resolveGuestPath(path);
        if (!host) { state.r[0] = 0U; (void)setGuestErrno(ENOENT); return core::Status::ok(); }
        std::error_code ec;
        if (!std::filesystem::is_directory(*host, ec)) { state.r[0] = 0U; (void)setGuestErrno(ec ? EIO : ENOTDIR); return core::Status::ok(); }
        uint32_t token=0, dirent=0;
        status=heap_.allocateZeroed(1U,4U,token); if(!status) return status;
        status=heap_.allocateZeroed(1U,1048U,dirent); if(!status){ (void)heap_.deallocate(token); return status; }
        DirectoryState ds; ds.direntAddress=dirent;
        ds.entries.push_back({".",4U,0U}); ds.entries.push_back({"..",4U,0U});
        for (std::filesystem::directory_iterator it(*host, ec), end; !ec && it!=end; it.increment(ec)) {
            auto name=it->path().filename().string(); if(name.size()>1023U) continue;
            uint8_t type=0U; std::error_code te;
            if(it->is_directory(te)) type=4U; else if(it->is_regular_file(te)) type=8U; else if(it->is_symlink(te)) type=10U;
            ds.entries.push_back({std::move(name),type,static_cast<uint64_t>(std::hash<std::string>{}(it->path().string()))});
        }
        if(ec){ (void)heap_.deallocate(dirent); (void)heap_.deallocate(token); state.r[0]=0U; (void)setGuestErrno(EIO); return core::Status::ok(); }
        directories_.emplace(token,std::move(ds)); state.r[0]=token; return core::Status::ok();
    }
    auto it=directories_.find(state.r[0]);
    if(it==directories_.end()){ state.r[0]= recipe=="dir-close" ? static_cast<uint32_t>(-1) : 0U; (void)setGuestErrno(EBADF); return core::Status::ok(); }
    if(recipe=="dir-close") { (void)heap_.deallocate(it->second.direntAddress); (void)heap_.deallocate(it->first); directories_.erase(it); state.r[0]=0U; return core::Status::ok(); }
    if(recipe!="dir-read") return unsupported(recipe);
    auto& ds=it->second; if(ds.index>=ds.entries.size()){ state.r[0]=0U; return core::Status::ok(); }
    const auto& e=ds.entries[ds.index++]; std::array<uint8_t,1048> out{};
    auto put16=[&](size_t o,uint16_t v){out[o]=static_cast<uint8_t>(v);out[o+1]=static_cast<uint8_t>(v>>8);};
    auto put64=[&](size_t o,uint64_t v){for(int i=0;i<8;i++) out[o+i]=static_cast<uint8_t>(v>>(8*i));};
    put64(0,e.inode); put64(8,ds.index); const uint16_t reclen=static_cast<uint16_t>((22U+e.name.size()+3U)&~3U);
    put16(16,reclen); put16(18,static_cast<uint16_t>(e.name.size())); out[20]=e.type;
    std::memcpy(out.data()+21,e.name.data(),e.name.size()); out[21+e.name.size()]=0;
    auto status=memory_.write(ds.direntAddress,out); if(!status) return status; state.r[0]=ds.direntAddress; return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokeFileStat(std::string_view recipe, Arm32State& state) {
    if (files_ == nullptr) return unsupported(recipe);
    const uint32_t outputAddress = state.r[1];
    DarwinFileMetadata metadata{};
    int errorNumber = 0;
    core::Status status;
    if (recipe == "fs-stat-path") {
        std::string path;
        status = memory_.readCString(state.r[0], 4096U, path);
        if (!status) return status;
        status = files_->statPath(path, metadata, errorNumber);
    } else {
        status = files_->statFile(static_cast<int32_t>(state.r[0]), metadata, errorNumber);
    }
    if (!status) return status;
    if (errorNumber != 0) {
        (void)setGuestErrno(errorNumber);
        state.r[0] = static_cast<uint32_t>(-1);
        return core::Status::ok();
    }
    if (metadata.links > std::numeric_limits<uint16_t>::max() ||
        metadata.accessSeconds < std::numeric_limits<int32_t>::min() || metadata.accessSeconds > std::numeric_limits<int32_t>::max() ||
        metadata.modifySeconds < std::numeric_limits<int32_t>::min() || metadata.modifySeconds > std::numeric_limits<int32_t>::max() ||
        metadata.changeSeconds < std::numeric_limits<int32_t>::min() || metadata.changeSeconds > std::numeric_limits<int32_t>::max() ||
        metadata.birthSeconds < std::numeric_limits<int32_t>::min() || metadata.birthSeconds > std::numeric_limits<int32_t>::max()) {
        (void)setGuestErrno(EOVERFLOW);
        state.r[0] = static_cast<uint32_t>(-1);
        return core::Status::ok();
    }
    std::array<uint8_t,108> out{};
    auto put16=[&](size_t o,uint16_t v){ out[o]=static_cast<uint8_t>(v); out[o+1]=static_cast<uint8_t>(v>>8); };
    auto put32=[&](size_t o,uint32_t v){ for(int i=0;i<4;i++) out[o+i]=static_cast<uint8_t>(v>>(8*i)); };
    auto put64=[&](size_t o,uint64_t v){ for(int i=0;i<8;i++) out[o+i]=static_cast<uint8_t>(v>>(8*i)); };
    uint16_t typeBits=0;
    switch(metadata.kind){
      case DarwinFileMetadata::Kind::Regular: typeBits=0100000; break;
      case DarwinFileMetadata::Kind::Directory: typeBits=0040000; break;
      case DarwinFileMetadata::Kind::Symlink: typeBits=0120000; break;
      case DarwinFileMetadata::Kind::Character: typeBits=0020000; break;
      case DarwinFileMetadata::Kind::Block: typeBits=0060000; break;
      case DarwinFileMetadata::Kind::Fifo: typeBits=0010000; break;
      case DarwinFileMetadata::Kind::Socket: typeBits=0140000; break;
      default: break;
    }
    put32(0,static_cast<uint32_t>(metadata.device));
    put16(4,static_cast<uint16_t>(typeBits | (metadata.permissions & 07777U)));
    put16(6,static_cast<uint16_t>(metadata.links));
    put64(8,metadata.inode); put32(16,metadata.uid); put32(20,metadata.gid); put32(24,static_cast<uint32_t>(metadata.rdevice));
    auto putTime=[&](size_t o,int64_t sec,int32_t ns){ put32(o,static_cast<uint32_t>(static_cast<int32_t>(sec))); put32(o+4,static_cast<uint32_t>(ns)); };
    putTime(28,metadata.accessSeconds,metadata.accessNanos); putTime(36,metadata.modifySeconds,metadata.modifyNanos);
    putTime(44,metadata.changeSeconds,metadata.changeNanos); putTime(52,metadata.birthSeconds,metadata.birthNanos);
    put64(60,metadata.size); put64(68,metadata.blocks); put32(76,metadata.blockSize); put32(80,metadata.flags); put32(84,metadata.generation);
    status = memory_.write(outputAddress,out); if(!status) return status;
    state.r[0]=0U; return core::Status::ok();
}

core::Status CAbi32RecipeRuntime::invokePthread(std::string_view recipe,
                                                     Arm32State& state) {
    int32_t result = 0;
    core::Status status;
    if (recipe == "pthread-mutex-init")
        status = pthreads_.initializeMutex(state.r[0], state.r[1], result);
    else if (recipe == "pthread-mutex-destroy")
        status = pthreads_.destroyMutex(state.r[0], result);
    else if (recipe == "pthread-mutex-lock")
        status = pthreads_.lockMutex(state.r[0], result);
    else if (recipe == "pthread-mutex-unlock")
        status = pthreads_.unlockMutex(state.r[0], result);
    else if (recipe == "pthread-mutexattr-init")
        status = pthreads_.initializeMutexAttributes(state.r[0], result);
    else if (recipe == "pthread-mutexattr-settype")
        status = pthreads_.setMutexAttributeType(state.r[0], static_cast<int32_t>(state.r[1]), result);
    else if (recipe == "pthread-cond-signal")
        status = pthreads_.signalCondition(state.r[0], result);
    else if (recipe == "pthread-cond-wait")
        status = pthreads_.waitCondition(state.r[0], state.r[1], result);
    else
        return unsupported(recipe);
    state.r[0] = static_cast<uint32_t>(result);
    return status;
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
