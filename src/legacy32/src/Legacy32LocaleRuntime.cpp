#include <Legacy32LocaleRuntime.h>

#include <AOT32MemoryArena.h>
#include <Legacy32GuestHeap.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <limits>

namespace mosaic::legacy32 {
namespace {

constexpr size_t kMaximumConversionBytes = 1U << 20U;

core::Status invalid(std::string message) {
    return core::Status::error(core::StatusCode::InvalidArgument, std::move(message));
}

uint32_t negativeSizeResult(unsigned magnitude) {
    return std::numeric_limits<uint32_t>::max() - (magnitude - 1U);
}

} // namespace

bool Legacy32LocaleRuntime::handles(std::string_view symbol) const {
    return symbol == "mbtowc_l" || symbol == "mbrtowc" || symbol == "mbrtowc_l" ||
           symbol == "mbrlen_l" || symbol == "wcrtomb" || symbol == "wcrtomb_l" ||
           symbol == "mbsrtowcs_l" || symbol == "mbsnrtowcs_l" ||
           symbol == "wcsnrtombs_l" || symbol == "newlocale" ||
           symbol == "uselocale" || symbol == "freelocale" ||
           symbol == "wcscoll_l" || symbol == "wcsxfrm_l" ||
           symbol == "wctob_l" || symbol == "wcslen" || symbol == "wcscpy" ||
           symbol == "wmemchr" || symbol == "wmemcmp";
}

core::Status Legacy32LocaleRuntime::readGuestU32(uint32_t address, uint32_t& value) const {
    std::array<uint8_t, 4> bytes{};
    auto status = memory_.read(address, bytes);
    if (!status) return status;
    value = static_cast<uint32_t>(bytes[0]) |
            (static_cast<uint32_t>(bytes[1]) << 8U) |
            (static_cast<uint32_t>(bytes[2]) << 16U) |
            (static_cast<uint32_t>(bytes[3]) << 24U);
    return core::Status::ok();
}

core::Status Legacy32LocaleRuntime::writeGuestU32(uint32_t address, uint32_t value) {
    const std::array<uint8_t, 4> bytes{{
        static_cast<uint8_t>(value), static_cast<uint8_t>(value >> 8U),
        static_cast<uint8_t>(value >> 16U), static_cast<uint8_t>(value >> 24U)}};
    return memory_.write(address, bytes);
}

core::Status Legacy32LocaleRuntime::readStackWord(
    const Arm32State& state, uint32_t offset, uint32_t& value) const {
    return readGuestU32(state.sp + offset, value);
}

Legacy32LocaleRuntime::DecodeResult
Legacy32LocaleRuntime::decodeUtf8(uint32_t address, size_t available) const {
    DecodeResult result;
    if (address == 0U || available == 0U) {
        result.incomplete = available == 0U;
        return result;
    }

    auto readByte = [&](size_t offset, uint8_t& byte) {
        std::array<uint8_t, 1> bytes{};
        if (!memory_.read(address + static_cast<uint32_t>(offset), bytes)) return false;
        byte = bytes[0];
        return true;
    };

    uint8_t first = 0U;
    if (!readByte(0U, first)) return result;
    if (first < 0x80U) {
        result.codepoint = first;
        result.consumed = 1U;
        result.valid = true;
        return result;
    }

    size_t needed = 0U;
    uint32_t codepoint = 0U;
    if ((first & 0xE0U) == 0xC0U) { needed = 2U; codepoint = first & 0x1FU; }
    else if ((first & 0xF0U) == 0xE0U) { needed = 3U; codepoint = first & 0x0FU; }
    else if ((first & 0xF8U) == 0xF0U) { needed = 4U; codepoint = first & 0x07U; }
    else return result;

    if (available < needed) {
        result.incomplete = true;
        return result;
    }
    for (size_t index = 1U; index < needed; ++index) {
        uint8_t byte = 0U;
        if (!readByte(index, byte) || (byte & 0xC0U) != 0x80U) return result;
        codepoint = (codepoint << 6U) | (byte & 0x3FU);
    }
    const uint32_t minimum = needed == 2U ? 0x80U :
                             needed == 3U ? 0x800U : 0x10000U;
    if (codepoint < minimum || codepoint > 0x10FFFFU ||
        (codepoint >= 0xD800U && codepoint <= 0xDFFFU)) {
        return result;
    }
    result.codepoint = codepoint;
    result.consumed = needed;
    result.valid = true;
    return result;
}

core::Status Legacy32LocaleRuntime::encodeUtf8(
    uint32_t codepoint, uint8_t out[4], size_t& length) const {
    length = 0U;
    if (codepoint <= 0x7FU) {
        out[0] = static_cast<uint8_t>(codepoint); length = 1U;
    } else if (codepoint <= 0x7FFU) {
        out[0] = 0xC0U | static_cast<uint8_t>(codepoint >> 6U);
        out[1] = 0x80U | static_cast<uint8_t>(codepoint & 0x3FU); length = 2U;
    } else if (codepoint <= 0xFFFFU && !(codepoint >= 0xD800U && codepoint <= 0xDFFFU)) {
        out[0] = 0xE0U | static_cast<uint8_t>(codepoint >> 12U);
        out[1] = 0x80U | static_cast<uint8_t>((codepoint >> 6U) & 0x3FU);
        out[2] = 0x80U | static_cast<uint8_t>(codepoint & 0x3FU); length = 3U;
    } else if (codepoint <= 0x10FFFFU) {
        out[0] = 0xF0U | static_cast<uint8_t>(codepoint >> 18U);
        out[1] = 0x80U | static_cast<uint8_t>((codepoint >> 12U) & 0x3FU);
        out[2] = 0x80U | static_cast<uint8_t>((codepoint >> 6U) & 0x3FU);
        out[3] = 0x80U | static_cast<uint8_t>(codepoint & 0x3FU); length = 4U;
    } else {
        return invalid("Legacy32 wide character is outside Unicode range");
    }
    return core::Status::ok();
}

core::Status Legacy32LocaleRuntime::invokeMbToWc(
    bool restartable, bool explicitLocale, Arm32State& state) {
    const uint32_t destination = state.r[0];
    const uint32_t source = state.r[1];
    const size_t available = state.r[2];
    if (explicitLocale && restartable) {
        uint32_t locale = 0U;
        auto status = readStackWord(state, 0U, locale);
        if (!status) return status;
        (void)locale;
    }
    if (source == 0U) {
        state.r[0] = 0U;
        return core::Status::ok();
    }
    const DecodeResult decoded = decodeUtf8(source, std::min<size_t>(available, 4U));
    if (!decoded.valid) {
        state.r[0] = restartable && decoded.incomplete
            ? negativeSizeResult(2U) : std::numeric_limits<uint32_t>::max();
        return core::Status::ok();
    }
    if (destination != 0U) {
        auto status = writeGuestU32(destination, decoded.codepoint);
        if (!status) return status;
    }
    state.r[0] = decoded.codepoint == 0U ? 0U : static_cast<uint32_t>(decoded.consumed);
    return core::Status::ok();
}

core::Status Legacy32LocaleRuntime::invokeWcToMb(
    bool explicitLocale, Arm32State& state) {
    const uint32_t destination = state.r[0];
    const uint32_t codepoint = state.r[1];
    (void)explicitLocale;
    if (destination == 0U) {
        state.r[0] = 1U;
        return core::Status::ok();
    }
    uint8_t bytes[4]{};
    size_t length = 0U;
    auto status = encodeUtf8(codepoint, bytes, length);
    if (!status) {
        state.r[0] = std::numeric_limits<uint32_t>::max();
        return core::Status::ok();
    }
    status = memory_.write(destination, std::span<const uint8_t>(bytes, length));
    if (!status) return status;
    state.r[0] = static_cast<uint32_t>(length);
    return core::Status::ok();
}

core::Status Legacy32LocaleRuntime::invokeLocaleLifecycle(
    std::string_view symbol, Arm32State& state) {
    if (symbol == "newlocale") {
        std::string name;
        auto status = memory_.readCString(state.r[1], 256U, name);
        if (!status) { state.r[0] = 0U; return status; }

        uint32_t handle = 0U;
        status = heap_.allocate(16U, handle);
        if (!status) { state.r[0] = 0U; return status; }
        const std::array<uint8_t, 16> zero{};
        status = memory_.write(handle, zero);
        if (!status) {
            (void)heap_.deallocate(handle);
            state.r[0] = 0U;
            return status;
        }
        locales_[handle] = Locale{name, name != "C" && name != "POSIX"};
        state.r[0] = handle;
        return core::Status::ok();
    }

    if (symbol == "uselocale") {
        const uint32_t requested = state.r[0];
        const uint32_t previous = currentLocale_;
        if (requested != 0U) {
            if (requested == std::numeric_limits<uint32_t>::max())
                currentLocale_ = 0U;
            else if (locales_.contains(requested))
                currentLocale_ = requested;
        }
        state.r[0] = previous;
        return core::Status::ok();
    }

    if (symbol == "freelocale") {
        const uint32_t handle = state.r[0];
        if (handle != 0U && handle != std::numeric_limits<uint32_t>::max()) {
            locales_.erase(handle);
            if (currentLocale_ == handle) currentLocale_ = 0U;
            (void)heap_.deallocate(handle);
        }
        state.r[0] = 0U;
        return core::Status::ok();
    }
    return invalid("Legacy32 locale lifecycle symbol is unsupported");
}

core::Status Legacy32LocaleRuntime::invokeMbsToWcs(
    bool boundedInput, Arm32State& state) {
    const uint32_t destination = state.r[0];
    const uint32_t sourcePointerAddress = state.r[1];
    const size_t inputLimit = boundedInput ? state.r[2] : kMaximumConversionBytes;
    const size_t outputLimit = boundedInput ? state.r[3] : state.r[2];
    uint32_t source = 0U;
    auto status = readGuestU32(sourcePointerAddress, source);
    if (!status) return status;
    if (source == 0U) { state.r[0] = 0U; return core::Status::ok(); }

    size_t consumed = 0U;
    size_t produced = 0U;
    const size_t effectiveOutputLimit =
        destination == 0U ? std::numeric_limits<size_t>::max() : outputLimit;
    while (consumed < inputLimit && produced < effectiveOutputLimit) {
        const size_t available = std::min<size_t>(4U, inputLimit - consumed);
        const DecodeResult decoded = decodeUtf8(source + static_cast<uint32_t>(consumed), available);
        if (!decoded.valid) {
            if (decoded.incomplete && boundedInput) break;
            state.r[0] = std::numeric_limits<uint32_t>::max();
            return core::Status::ok();
        }

        if (decoded.codepoint == 0U) {
            if (destination != 0U) {
                status = writeGuestU32(destination + static_cast<uint32_t>(produced * 4U), 0U);
                if (!status) return status;
                status = writeGuestU32(sourcePointerAddress, 0U);
                if (!status) return status;
            }
            state.r[0] = static_cast<uint32_t>(produced);
            return core::Status::ok();
        }
        if (destination != 0U) {
            status = writeGuestU32(destination + static_cast<uint32_t>(produced * 4U),
                                   decoded.codepoint);
            if (!status) return status;
        }
        consumed += decoded.consumed;
        ++produced;
    }

    if (destination != 0U) {
        status = writeGuestU32(sourcePointerAddress, source + static_cast<uint32_t>(consumed));
        if (!status) return status;
    }
    state.r[0] = static_cast<uint32_t>(produced);
    return core::Status::ok();
}

core::Status Legacy32LocaleRuntime::invokeWcsToMbs(Arm32State& state) {
    const uint32_t destination = state.r[0];
    const uint32_t sourcePointerAddress = state.r[1];
    const size_t wideLimit = state.r[2];
    const size_t outputLimit = state.r[3];
    uint32_t source = 0U;
    auto status = readGuestU32(sourcePointerAddress, source);
    if (!status) return status;
    if (source == 0U) { state.r[0] = 0U; return core::Status::ok(); }

    size_t produced = 0U;
    size_t index = 0U;

    const size_t effectiveOutputLimit =
        destination == 0U ? std::numeric_limits<size_t>::max() : outputLimit;
    while (index < wideLimit) {
        uint32_t codepoint = 0U;
        status = readGuestU32(source + static_cast<uint32_t>(index * 4U), codepoint);
        if (!status) return status;
        if (codepoint == 0U) {
            if (destination != 0U) {
                if (produced < effectiveOutputLimit) {
                    const uint8_t zero = 0U;
                    status = memory_.write(destination + static_cast<uint32_t>(produced),
                                           std::span<const uint8_t>(&zero, 1U));
                    if (!status) return status;
                }
                status = writeGuestU32(sourcePointerAddress, 0U);
                if (!status) return status;
            }
            state.r[0] = static_cast<uint32_t>(produced);
            return core::Status::ok();
        }

        uint8_t bytes[4]{};
        size_t length = 0U;
        status = encodeUtf8(codepoint, bytes, length);
        if (!status) {
            state.r[0] = std::numeric_limits<uint32_t>::max();
            return core::Status::ok();
        }
        if (produced + length > effectiveOutputLimit) break;
        if (destination != 0U) {
            status = memory_.write(destination + static_cast<uint32_t>(produced),
                                   std::span<const uint8_t>(bytes, length));
            if (!status) return status;
        }
        produced += length;
        ++index;

    }

    if (destination != 0U) {
        status = writeGuestU32(sourcePointerAddress, source + static_cast<uint32_t>(index * 4U));
        if (!status) return status;
    }
    state.r[0] = static_cast<uint32_t>(produced);
    return core::Status::ok();
}

core::Status Legacy32LocaleRuntime::invokeWideCollation(
    std::string_view symbol, Arm32State& state) {
    auto lengthOf = [&](uint32_t address, size_t& length) -> core::Status {
        length = 0U;
        while (length < kMaximumConversionBytes / 4U) {
            uint32_t value = 0U;
            auto status = readGuestU32(address + static_cast<uint32_t>(length * 4U), value);
            if (!status) return status;
            if (value == 0U) return core::Status::ok();
            ++length;
        }
        return invalid("Legacy32 wide string exceeds conversion limit");
    };

    if (symbol == "wcslen") {
        size_t length = 0U;
        auto status = lengthOf(state.r[0], length);
        if (!status) return status;
        state.r[0] = static_cast<uint32_t>(length);
        return core::Status::ok();
    }

    if (symbol == "wcscpy") {
        size_t length = 0U;
        auto status = lengthOf(state.r[1], length);
        if (!status) return status;
        const size_t bytes = (length + 1U) * 4U;
        status = memory_.validate(state.r[0], bytes, MemoryAccess::Write);
        if (!status) return status;
        status = memory_.validate(state.r[1], bytes, MemoryAccess::Read);
        if (!status) return status;
        std::memmove(memory_.base() + state.r[0], memory_.base() + state.r[1], bytes);
        return core::Status::ok();
    }

    if (symbol == "wmemchr") {
        const uint32_t source = state.r[0];
        const uint32_t needle = state.r[1];
        const size_t count = state.r[2];
        state.r[0] = 0U;
        for (size_t index = 0U; index < count; ++index) {
            uint32_t value = 0U;
            auto status = readGuestU32(source + static_cast<uint32_t>(index * 4U), value);
            if (!status) return status;
            if (value == needle) {
                state.r[0] = source + static_cast<uint32_t>(index * 4U);
                break;
            }
        }
        return core::Status::ok();
    }

    if (symbol == "wmemcmp") {
        const size_t count = state.r[2];
        int32_t result = 0;
        for (size_t index = 0U; index < count; ++index) {
            uint32_t lhs = 0U, rhs = 0U;
            auto status = readGuestU32(state.r[0] + static_cast<uint32_t>(index * 4U), lhs);
            if (!status) return status;
            status = readGuestU32(state.r[1] + static_cast<uint32_t>(index * 4U), rhs);
            if (!status) return status;
            if (lhs != rhs) { result = lhs < rhs ? -1 : 1; break; }
        }
        state.r[0] = static_cast<uint32_t>(result);
        return core::Status::ok();
    }

    if (symbol == "wctob_l") {
        state.r[0] = state.r[0] <= 0x7FU
            ? state.r[0] : std::numeric_limits<uint32_t>::max();
        return core::Status::ok();
    }

    size_t lhsLength = 0U, rhsLength = 0U;
    auto status = lengthOf(state.r[0], lhsLength);
    if (!status) return status;
    if (symbol == "wcscoll_l") {
        status = lengthOf(state.r[1], rhsLength);
        if (!status) return status;
        const size_t common = std::min(lhsLength, rhsLength);
        int32_t comparison = 0;
        for (size_t index = 0U; index < common; ++index) {
            uint32_t lhs = 0U, rhs = 0U;
            status = readGuestU32(state.r[0] + static_cast<uint32_t>(index * 4U), lhs);
            if (!status) return status;
            status = readGuestU32(state.r[1] + static_cast<uint32_t>(index * 4U), rhs);
            if (!status) return status;
            if (lhs != rhs) { comparison = lhs < rhs ? -1 : 1; break; }
        }
        if (comparison == 0 && lhsLength != rhsLength)
            comparison = lhsLength < rhsLength ? -1 : 1;
        state.r[0] = static_cast<uint32_t>(comparison);
        return core::Status::ok();
    }

    if (symbol == "wcsxfrm_l") {
        const uint32_t destination = state.r[0];
        const uint32_t source = state.r[1];
        const size_t capacity = state.r[2];
        size_t length = 0U;
        status = lengthOf(source, length);
        if (!status) return status;
        if (destination != 0U && capacity != 0U) {
            const size_t copied = std::min(length, capacity - 1U);
            for (size_t index = 0U; index < copied; ++index) {
                uint32_t value = 0U;
                status = readGuestU32(source + static_cast<uint32_t>(index * 4U), value);
                if (!status) return status;
                status = writeGuestU32(destination + static_cast<uint32_t>(index * 4U), value);
                if (!status) return status;
            }
            status = writeGuestU32(destination + static_cast<uint32_t>(copied * 4U), 0U);
            if (!status) return status;
        }
        state.r[0] = static_cast<uint32_t>(length);
        return core::Status::ok();
    }

    return invalid("Legacy32 wide-character symbol is unsupported");
}

core::Status Legacy32LocaleRuntime::invoke(std::string_view symbol, Arm32State& state) {
    if (symbol == "newlocale" || symbol == "uselocale" || symbol == "freelocale")
        return invokeLocaleLifecycle(symbol, state);

    if (symbol == "mbtowc_l")
        return invokeMbToWc(false, true, state);
    if (symbol == "mbrtowc")
        return invokeMbToWc(true, false, state);
    if (symbol == "mbrtowc_l")
        return invokeMbToWc(true, true, state);

    if (symbol == "mbrlen_l") {
        Arm32State converted = state;
        converted.r[0] = 0U;
        converted.r[1] = state.r[0];
        converted.r[2] = state.r[1];
        converted.r[3] = state.r[2];
        auto status = invokeMbToWc(true, false, converted);
        if (!status) return status;
        state.r[0] = converted.r[0];
        return core::Status::ok();
    }

    if (symbol == "wcrtomb")
        return invokeWcToMb(false, state);
    if (symbol == "wcrtomb_l")
        return invokeWcToMb(true, state);
    if (symbol == "mbsrtowcs_l")
        return invokeMbsToWcs(false, state);
    if (symbol == "mbsnrtowcs_l")
        return invokeMbsToWcs(true, state);
    if (symbol == "wcsnrtombs_l")
        return invokeWcsToMbs(state);

    return invokeWideCollation(symbol, state);
}

} // namespace mosaic::legacy32
