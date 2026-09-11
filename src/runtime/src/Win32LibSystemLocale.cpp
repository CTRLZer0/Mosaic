// Mosaic — Darwin locale facade for Win32 translated guests.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32LibSystemLocale.h"

#if defined(_WIN32)

#include <algorithm>
#include <array>
#include <climits>
#include <cstdint>
#include <cstring>
#include <string>

#include <mosaic/exec/AArch64HostCallBridge.h>

#include "Win32GuestHeap.h"
#include "Win32ProviderBridge.h"
#include "Win32ProviderMemory.h"

namespace mosaic::runtime::detail {
namespace {

constexpr uint64_t kSizeError = ~uint64_t{0};
constexpr uint64_t kSizeIncomplete = ~uint64_t{1};

std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}

bool supportedLocaleName(std::string_view name) {
    return name.empty() || name == "C" || name == "POSIX" ||
           name == "C.UTF-8" || name == "C.UTF8" || name == "UTF-8" ||
           name == "en_US.UTF-8" || name == "en_US.UTF8";
}struct Utf8DecodeResult {
    uint32_t codePoint = 0;
    size_t consumed = 0;
    bool incomplete = false;
    bool valid = false;
};

Utf8DecodeResult decodeUtf8(const uint8_t* bytes, size_t available) {
    if (available == 0) return {0, 0, true, false};
    const uint8_t first = bytes[0];
    if (first < 0x80) return {first, 1, false, true};
    size_t needed = 0;
    uint32_t value = 0;
    uint32_t minimum = 0;
    if ((first & 0xe0U) == 0xc0U) { needed = 2; value = first & 0x1fU; minimum = 0x80; }
    else if ((first & 0xf0U) == 0xe0U) { needed = 3; value = first & 0x0fU; minimum = 0x800; }
    else if ((first & 0xf8U) == 0xf0U) { needed = 4; value = first & 0x07U; minimum = 0x10000; }
    else return {};
    if (available < needed) return {0, 0, true, false};
    for (size_t index = 1; index < needed; ++index) {
        if ((bytes[index] & 0xc0U) != 0x80U) return {};
        value = (value << 6U) | (bytes[index] & 0x3fU);
    }
    if (value < minimum || value > 0x10ffffU ||
        (value >= 0xd800U && value <= 0xdfffU)) return {};
    return {value, needed, false, true};
}size_t encodeUtf8(uint32_t codePoint, std::array<uint8_t, 4>& out) {
    if (codePoint <= 0x7fU) { out[0] = static_cast<uint8_t>(codePoint); return 1; }
    if (codePoint <= 0x7ffU) {
        out[0] = static_cast<uint8_t>(0xc0U | (codePoint >> 6U));
        out[1] = static_cast<uint8_t>(0x80U | (codePoint & 0x3fU));
        return 2;
    }
    if (codePoint >= 0xd800U && codePoint <= 0xdfffU) return 0;
    if (codePoint <= 0xffffU) {
        out[0] = static_cast<uint8_t>(0xe0U | (codePoint >> 12U));
        out[1] = static_cast<uint8_t>(0x80U | ((codePoint >> 6U) & 0x3fU));
        out[2] = static_cast<uint8_t>(0x80U | (codePoint & 0x3fU));
        return 3;
    }
    if (codePoint > 0x10ffffU) return 0;
    out[0] = static_cast<uint8_t>(0xf0U | (codePoint >> 18U));
    out[1] = static_cast<uint8_t>(0x80U | ((codePoint >> 12U) & 0x3fU));
    out[2] = static_cast<uint8_t>(0x80U | ((codePoint >> 6U) & 0x3fU));
    out[3] = static_cast<uint8_t>(0x80U | (codePoint & 0x3fU));
    return 4;
}

bool readGuestPointer(const exec::AArch64GuestServiceCallFrame& frame,
                      uint64_t address, uint64_t& value) {
    const auto* bytes = readableGuestBytes(frame, address, sizeof(value));
    if (!bytes) return false;
    std::memcpy(&value, bytes, sizeof(value));
    return true;
}bool writeGuestPointer(const exec::AArch64GuestServiceCallFrame& frame,
                       uint64_t address, uint64_t value) {
    auto* bytes = writableGuestBytes(frame, address, sizeof(value));
    if (!bytes) return false;
    std::memcpy(bytes, &value, sizeof(value));
    return true;
}

core::Status writeCodePoint(const exec::AArch64GuestServiceCallFrame& frame,
                            uint64_t address, uint32_t value) {
    if (address == 0) return core::Status::ok();
    auto* destination = writableGuestBytes(frame, address, sizeof(value));
    if (!destination) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "locale conversion destination is unmapped");
    }
    std::memcpy(destination, &value, sizeof(value));
    return core::Status::ok();
}

core::Status readLocaleString(const exec::AArch64GuestServiceCallFrame& frame,
                              uint64_t address, std::string& out) {
    if (address == 0) { out.clear(); return core::Status::ok(); }
    return readGuestCString(frame, address, out, "locale name", 4096);
}

}  // namespacenamespace mosaic::runtime::detail {
namespace {

struct DarwinLconv {
    uint64_t decimalPoint = 0, thousandsSep = 0, grouping = 0;
    uint64_t intCurrSymbol = 0, currencySymbol = 0, monDecimalPoint = 0;
    uint64_t monThousandsSep = 0, monGrouping = 0, positiveSign = 0, negativeSign = 0;
    std::array<unsigned char, 16> numericFields{};
};
static_assert(sizeof(DarwinLconv) == 96);

uint8_t* heapBytes(Win32GuestHeap& heap, uint64_t address, size_t size) {
    if (!heap.contains(address, size)) return nullptr;
    return heap.hostBase() + static_cast<size_t>(address - heap.guestBase());
}

uint64_t storeCString(Win32GuestHeap& heap, std::string_view text) {
    const uint64_t address = heap.allocate(text.size() + 1, 1);
    auto* bytes = heapBytes(heap, address, text.size() + 1);
    if (!bytes) return 0;
    std::memcpy(bytes, text.data(), text.size());
    bytes[text.size()] = 0;
    return address;
}

}  // namespace

core::Status Win32LibSystemLocale::initialize(Win32GuestHeap& heap) {
    heap_ = &heap;
    localeToken_ = heap.allocate(sizeof(uint64_t), alignof(uint64_t));
    localeName_ = storeCString(heap, "C");
    codeset_ = storeCString(heap, "UTF-8");
    emptyString_ = storeCString(heap, "");
    decimalPoint_ = storeCString(heap, ".");
    lconv_ = heap.allocate(sizeof(DarwinLconv), alignof(uint64_t));
    if (!localeToken_ || !localeName_ || !codeset_ || !emptyString_ ||
        !decimalPoint_ || !lconv_) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "translated locale storage allocation failed");
    }
    DarwinLconv value{};
    value.decimalPoint = decimalPoint_;
    value.thousandsSep = emptyString_;
    value.grouping = emptyString_;
    value.intCurrSymbol = emptyString_;
    value.currencySymbol = emptyString_;
    value.monDecimalPoint = emptyString_;
    value.monThousandsSep = emptyString_;
    value.monGrouping = emptyString_;
    value.positiveSign = emptyString_;
    value.negativeSign = emptyString_;
    value.numericFields.fill(static_cast<unsigned char>(CHAR_MAX));
    auto* bytes = heapBytes(heap, lconv_, sizeof(value));
    if (!bytes) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "translated locale storage is not addressable");
    }
    std::memcpy(bytes, &value, sizeof(value));
    return core::Status::ok();
}

core::Status Win32LibSystemLocale::bind(std::string_view symbolName,
                                        exec::AArch64HostCallBridge& bridge,
                                        uint64_t& guestAddress,
                                        bool& handled) {
    handled = true;
    if (heap_ == nullptr) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "translated locale provider is not initialized");
    }
    const std::string symbol(bareSymbol(symbolName));
    const bool supported = symbol == "newlocale" || symbol == "freelocale" ||
                           symbol == "setlocale" || symbol == "uselocale" ||
                           symbol == "nl_langinfo" || symbol == "nl_langinfo_l" ||
                           symbol == "localeconv_l" || symbol == "strcoll_l" ||
                           symbol == "strxfrm_l" || symbol == "btowc_l" ||
                           symbol == "mbtowc_l" || symbol == "mbrtowc" ||
                           symbol == "mbrtowc_l" || symbol == "mbsrtowcs_l" ||
                           symbol == "mbsnrtowcs_l" || symbol == "wcrtomb" ||
                           symbol == "wcrtomb_l" || symbol == "___mb_cur_max" ||
                           symbol == "___mb_cur_max_l";
    if (!supported) { handled = false; return core::Status::ok(); }

    return bindWin32ProviderCall("libSystem", symbolName, bridge,
        [this, symbol](auto& frame) -> core::Status {
            if (symbol == "newlocale") {
                std::string name;
                auto status = readLocaleString(frame, frame.generalPurpose[1], name);
                if (!status) return status;
                frame.generalPurpose[0] = supportedLocaleName(name) ? localeToken_ : 0;
                return core::Status::ok();
            }
            if (symbol == "freelocale") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "___mb_cur_max" || symbol == "___mb_cur_max_l") {
                frame.generalPurpose[0] = 4;
                return core::Status::ok();
            }
            if (symbol == "uselocale") {
                frame.generalPurpose[0] = localeToken_;
                return core::Status::ok();
            }
            if (symbol == "nl_langinfo" || symbol == "nl_langinfo_l") {
                frame.generalPurpose[0] = frame.generalPurpose[0] == 0 ? codeset_ : emptyString_;
                return core::Status::ok();
            }
            if (symbol == "setlocale") {
                if (frame.generalPurpose[1] == 0) {
                    frame.generalPurpose[0] = localeName_;
                    return core::Status::ok();
                }
                std::string name;
                auto status = readLocaleString(frame, frame.generalPurpose[1], name);
                if (!status) return status;
                frame.generalPurpose[0] = supportedLocaleName(name) ? localeName_ : 0;
                return core::Status::ok();
            }            if (symbol == "localeconv_l") {
                frame.generalPurpose[0] = lconv_;
                return core::Status::ok();
            }
            if (symbol == "strcoll_l") {
                std::string left, right;
                auto status = readGuestCString(frame, frame.generalPurpose[0], left, "strcoll_l lhs");
                if (!status) return status;
                status = readGuestCString(frame, frame.generalPurpose[1], right, "strcoll_l rhs");
                if (!status) return status;
                frame.generalPurpose[0] = static_cast<uint64_t>(static_cast<int64_t>(left.compare(right)));
                return core::Status::ok();
            }
            if (symbol == "strxfrm_l") {
                std::string source;
                auto status = readGuestCString(frame, frame.generalPurpose[1], source, "strxfrm_l source");
                if (!status) return status;
                const size_t capacity = static_cast<size_t>(frame.generalPurpose[2]);
                if (capacity != 0 && frame.generalPurpose[0] != 0) {
                    auto* destination = writableGuestBytes(frame, frame.generalPurpose[0], capacity);
                    if (!destination) return core::Status::error(core::StatusCode::InvalidFormat,
                                                                 "strxfrm_l destination is unmapped");
                    const size_t copied = std::min(capacity - 1U, source.size());
                    std::memcpy(destination, source.data(), copied);
                    destination[copied] = 0;
                }
                frame.generalPurpose[0] = source.size();
                return core::Status::ok();
            }            if (symbol == "btowc_l") {
                const uint32_t value = static_cast<uint32_t>(frame.generalPurpose[0]);
                frame.generalPurpose[0] = value == 0xffffffffU || value > 0xffU
                    ? uint64_t{0xffffffffU} : static_cast<uint64_t>(value);
                return core::Status::ok();
            }
            if (symbol == "mbtowc_l" || symbol == "mbrtowc" || symbol == "mbrtowc_l") {
                const uint64_t destination = frame.generalPurpose[0];
                const uint64_t source = frame.generalPurpose[1];
                const size_t available = static_cast<size_t>(frame.generalPurpose[2]);
                if (source == 0) { frame.generalPurpose[0] = 0; return core::Status::ok(); }
                std::array<uint8_t, 4> input{};
                const size_t wanted = std::min<size_t>(available, input.size());
                size_t gathered = 0;
                for (; gathered < wanted; ++gathered) {
                    const auto* byte = readableGuestBytes(frame, source + gathered, 1);
                    if (!byte) break;
                    input[gathered] = *byte;
                }
                const auto decoded = decodeUtf8(input.data(), gathered);
                if (!decoded.valid) {
                    frame.generalPurpose[0] =
                        (symbol == "mbrtowc" || symbol == "mbrtowc_l") && decoded.incomplete
                            ? kSizeIncomplete : kSizeError;
                    return core::Status::ok();
                }
                auto status = writeCodePoint(frame, destination, decoded.codePoint);
                if (!status) return status;
                frame.generalPurpose[0] = decoded.codePoint == 0 ? 0 : decoded.consumed;
                return core::Status::ok();
            }
            if (symbol == "wcrtomb" || symbol == "wcrtomb_l") {
                if (frame.generalPurpose[0] == 0) {
                    frame.generalPurpose[0] = 1;
                    return core::Status::ok();
                }
                std::array<uint8_t, 4> encoded{};
                const size_t count = encodeUtf8(static_cast<uint32_t>(frame.generalPurpose[1]), encoded);
                if (count == 0) { frame.generalPurpose[0] = kSizeError; return core::Status::ok(); }
                auto* destination = writableGuestBytes(frame, frame.generalPurpose[0], count);
                if (!destination) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "wcrtomb_l destination is unmapped");
                }
                std::memcpy(destination, encoded.data(), count);
                frame.generalPurpose[0] = count;
                return core::Status::ok();
            }
            if (symbol == "mbsrtowcs_l" || symbol == "mbsnrtowcs_l") {
                const uint64_t destination = frame.generalPurpose[0];
                const uint64_t sourcePointerAddress = frame.generalPurpose[1];
                uint64_t source = 0;
                if (!readGuestPointer(frame, sourcePointerAddress, source)) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "multibyte source pointer is unmapped");
                }
                if (source == 0) { frame.generalPurpose[0] = 0; return core::Status::ok(); }
                const bool boundedInput = symbol == "mbsnrtowcs_l";
                const size_t inputLimit = boundedInput
                    ? static_cast<size_t>(frame.generalPurpose[2]) : (1U << 20);
                const size_t outputLimit = static_cast<size_t>(
                    frame.generalPurpose[boundedInput ? 3 : 2]);                size_t inputUsed = 0;
                size_t outputUsed = 0;
                bool terminated = false;
                while (inputUsed < inputLimit && (destination == 0 || outputUsed < outputLimit)) {
                    std::array<uint8_t, 4> input{};
                    size_t gathered = 0;
                    const size_t remaining = inputLimit - inputUsed;
                    for (; gathered < std::min<size_t>(input.size(), remaining); ++gathered) {
                        const auto* byte = readableGuestBytes(frame, source + inputUsed + gathered, 1);
                        if (!byte) break;
                        input[gathered] = *byte;
                        if (*byte == 0) { ++gathered; break; }
                    }
                    const auto decoded = decodeUtf8(input.data(), gathered);
                    if (!decoded.valid) {
                        if (decoded.incomplete && boundedInput) break;
                        frame.generalPurpose[0] = kSizeError;
                        return core::Status::ok();
                    }
                    if (decoded.codePoint == 0) {
                        if (destination != 0 && outputUsed < outputLimit) {
                            auto status = writeCodePoint(frame, destination + outputUsed * 4U, 0);
                            if (!status) return status;
                        }
                        terminated = true;
                        break;
                    }
                    if (destination != 0) {
                        auto status = writeCodePoint(frame, destination + outputUsed * 4U,
                                                     decoded.codePoint);
                        if (!status) return status;
                    }
                    inputUsed += decoded.consumed;
                    ++outputUsed;
                }                if (destination != 0) {
                    const uint64_t next = terminated ? 0 : source + inputUsed;
                    if (!writeGuestPointer(frame, sourcePointerAddress, next)) {
                        return core::Status::error(core::StatusCode::InvalidFormat,
                                                   "multibyte source pointer is not writable");
                    }
                }
                frame.generalPurpose[0] = outputUsed;
                return core::Status::ok();
            }
            return core::Status::error(core::StatusCode::Unsupported,
                                       "unsupported translated locale primitive: " + symbol);
        }, guestAddress);
}

}  // namespace mosaic::runtime::detail

#endif