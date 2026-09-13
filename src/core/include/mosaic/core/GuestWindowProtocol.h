/*
 * Mosaic — guest window surface wire protocol.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: runtime-neutral framing for IOSurface-backed guest window updates.
 *         Qt, Android and future runtime providers publish the same record so
 *         the host can keep one parser and one window presentation path.
 * Changelog:
 * - 2026-08-31: bound logical coordinates/stacking and make header dependencies explicit.
 * - 2026-08-31: accept LF/CRLF records directly from ProcessTransport.
 * - 2026-08-31: introduce generic surface marker with legacy Qt decoding.
 */
#pragma once

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace mosaic::core {

inline constexpr std::string_view kGuestWindowSurfaceMarker =
    "__MOSAIC_GUEST_WINDOW_SURFACE__";
inline constexpr std::string_view kLegacyQtWindowSurfaceMarker =
    "__MOSAIC_QT_WINDOW_SURFACE__";
inline constexpr uint32_t kGuestWindowMaximumExtent = 32768;
inline constexpr int64_t kGuestWindowMaximumCoordinate = 131072;
inline constexpr size_t kGuestWindowMaximumInputKeyLength = 160;

struct GuestWindowSurfaceUpdate {
    uint32_t surfaceID = 0;
    uint32_t surfaceWidth = 0;
    uint32_t surfaceHeight = 0;
    std::string inputKey;
    uint64_t windowID = 0;
    int64_t x = 0;
    int64_t y = 0;
    int64_t width = 0;
    int64_t height = 0;
    int64_t zOrder = 0;
    bool visible = false;
    bool alive = false;
    uint32_t screenWidth = 0;
    uint32_t screenHeight = 0;
};

inline bool isGuestWindowProtocolToken(std::string_view value) noexcept {
    if (value.empty() || value.size() > kGuestWindowMaximumInputKeyLength) return false;
    for (const unsigned char character : value) {
        const bool alphaNumeric =
            (character >= 'a' && character <= 'z') ||
            (character >= 'A' && character <= 'Z') ||
            (character >= '0' && character <= '9');
        if (!alphaNumeric && character != '.' && character != '_' && character != '-') return false;
    }
    return true;
}

inline bool validateGuestWindowSurfaceUpdate(const GuestWindowSurfaceUpdate& update) noexcept {
    if (update.windowID == 0 || !isGuestWindowProtocolToken(update.inputKey)) return false;
    if (update.screenWidth == 0 || update.screenHeight == 0 ||
        update.screenWidth > kGuestWindowMaximumExtent ||
        update.screenHeight > kGuestWindowMaximumExtent) return false;
    if (update.x < -kGuestWindowMaximumCoordinate ||
        update.x > kGuestWindowMaximumCoordinate ||
        update.y < -kGuestWindowMaximumCoordinate ||
        update.y > kGuestWindowMaximumCoordinate ||
        update.width < 0 || update.height < 0 ||
        update.width > static_cast<int64_t>(kGuestWindowMaximumExtent) ||
        update.height > static_cast<int64_t>(kGuestWindowMaximumExtent) ||
        update.zOrder < 0) return false;

    const bool hasWidth = update.surfaceWidth > 0;
    const bool hasHeight = update.surfaceHeight > 0;
    if (hasWidth != hasHeight) return false;
    if (hasWidth && (update.surfaceWidth > kGuestWindowMaximumExtent ||
                     update.surfaceHeight > kGuestWindowMaximumExtent)) return false;

    // surfaceID == 0 means there is no direct IOSurface identity. The record may
    // still carry non-zero dimensions when pixels are transported through the
    // runtime-neutral SurfaceSlot channel. Keeping 0x0 valid preserves the
    // metadata-only pre-presentation state.
    if (update.surfaceID == 0) return !hasWidth || hasHeight;
    return hasWidth && hasHeight;
}

namespace guest_window_protocol_detail {

template <typename Integer>
inline bool parseInteger(std::string_view text, Integer& value) noexcept {
    static_assert(std::is_integral_v<Integer>);
    if (text.empty()) return false;
    Integer parsed{};
    const char* begin = text.data();
    const char* end = text.data() + text.size();
    const auto result = std::from_chars(begin, end, parsed, 10);
    if (result.ec != std::errc{} || result.ptr != end) return false;
    value = parsed;
    return true;
}

template <typename Integer>
inline void appendInteger(std::string& output, Integer value) {
    static_assert(std::is_integral_v<Integer>);
    std::array<char, 32> buffer{};
    const auto result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value, 10);
    if (result.ec == std::errc{}) output.append(buffer.data(), result.ptr);
}

inline bool splitFields(std::string_view payload,
                        std::array<std::string_view, 14>& fields) noexcept {
    size_t offset = 0;
    for (size_t index = 0; index < fields.size(); ++index) {
        const size_t separator = payload.find(',', offset);
        if (index + 1 == fields.size()) {
            if (separator != std::string_view::npos) return false;
            fields[index] = payload.substr(offset);
            return true;
        }
        if (separator == std::string_view::npos) return false;
        fields[index] = payload.substr(offset, separator - offset);
        offset = separator + 1;
    }
    return false;
}

inline bool parseBool(std::string_view text, bool& value) noexcept {
    if (text == "0") {
        value = false;
        return true;
    }
    if (text == "1") {
        value = true;
        return true;
    }
    return false;
}

}  // namespace guest_window_protocol_detail

inline std::string encodeGuestWindowSurfaceUpdate(const GuestWindowSurfaceUpdate& update) {
    if (!validateGuestWindowSurfaceUpdate(update)) return {};

    std::string result;
    result.reserve(kGuestWindowSurfaceMarker.size() + update.inputKey.size() + 192);
    result.append(kGuestWindowSurfaceMarker);

    const auto appendSeparator = [&result]() { result.push_back(','); };
    guest_window_protocol_detail::appendInteger(result, update.surfaceID); appendSeparator();
    guest_window_protocol_detail::appendInteger(result, update.surfaceWidth); appendSeparator();
    guest_window_protocol_detail::appendInteger(result, update.surfaceHeight); appendSeparator();
    result.append(update.inputKey); appendSeparator();
    guest_window_protocol_detail::appendInteger(result, update.windowID); appendSeparator();
    guest_window_protocol_detail::appendInteger(result, update.x); appendSeparator();
    guest_window_protocol_detail::appendInteger(result, update.y); appendSeparator();
    guest_window_protocol_detail::appendInteger(result, update.width); appendSeparator();
    guest_window_protocol_detail::appendInteger(result, update.height); appendSeparator();
    guest_window_protocol_detail::appendInteger(result, update.zOrder); appendSeparator();
    guest_window_protocol_detail::appendInteger(result, update.visible ? 1 : 0); appendSeparator();
    guest_window_protocol_detail::appendInteger(result, update.alive ? 1 : 0); appendSeparator();
    guest_window_protocol_detail::appendInteger(result, update.screenWidth); appendSeparator();
    guest_window_protocol_detail::appendInteger(result, update.screenHeight);
    return result;
}

inline bool decodeGuestWindowSurfaceLine(std::string_view line,
                                         GuestWindowSurfaceUpdate& output) noexcept {
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.remove_suffix(1);

    std::string_view payload;
    if (line.starts_with(kGuestWindowSurfaceMarker)) {
        payload = line.substr(kGuestWindowSurfaceMarker.size());
    } else if (line.starts_with(kLegacyQtWindowSurfaceMarker)) {
        payload = line.substr(kLegacyQtWindowSurfaceMarker.size());
    } else {
        return false;
    }

    std::array<std::string_view, 14> fields{};
    if (!guest_window_protocol_detail::splitFields(payload, fields)) return false;

    GuestWindowSurfaceUpdate parsed;
    if (!guest_window_protocol_detail::parseInteger(fields[0], parsed.surfaceID) ||
        !guest_window_protocol_detail::parseInteger(fields[1], parsed.surfaceWidth) ||
        !guest_window_protocol_detail::parseInteger(fields[2], parsed.surfaceHeight) ||
        !isGuestWindowProtocolToken(fields[3]) ||
        !guest_window_protocol_detail::parseInteger(fields[4], parsed.windowID) ||
        !guest_window_protocol_detail::parseInteger(fields[5], parsed.x) ||
        !guest_window_protocol_detail::parseInteger(fields[6], parsed.y) ||
        !guest_window_protocol_detail::parseInteger(fields[7], parsed.width) ||
        !guest_window_protocol_detail::parseInteger(fields[8], parsed.height) ||
        !guest_window_protocol_detail::parseInteger(fields[9], parsed.zOrder) ||
        !guest_window_protocol_detail::parseBool(fields[10], parsed.visible) ||
        !guest_window_protocol_detail::parseBool(fields[11], parsed.alive) ||
        !guest_window_protocol_detail::parseInteger(fields[12], parsed.screenWidth) ||
        !guest_window_protocol_detail::parseInteger(fields[13], parsed.screenHeight)) {
        return false;
    }
    parsed.inputKey.assign(fields[3]);
    if (!validateGuestWindowSurfaceUpdate(parsed)) return false;
    output = std::move(parsed);
    return true;
}

}  // namespace mosaic::core
