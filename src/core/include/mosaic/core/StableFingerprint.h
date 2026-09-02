/*
 * Mosaic — stable cache fingerprint primitive.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: deterministic, platform-independent fingerprinting for cache keys.
 * This is deliberately not a cryptographic integrity primitive.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>

namespace mosaic::core {

class StableFingerprint128 {
public:
    void append(std::span<const uint8_t> bytes) noexcept {
        for (const uint8_t byte : bytes) {
            left_ ^= byte;
            left_ *= kPrime;
            right_ ^= static_cast<uint8_t>(byte + 0x9dU);
            right_ *= kPrime;
            right_ ^= right_ >> 32U;
        }
        appendSeparator();
    }

    void append(std::string_view text) noexcept {
        append(std::span<const uint8_t>(
            reinterpret_cast<const uint8_t*>(text.data()), text.size()));
    }

    template <typename T>
        requires std::is_integral_v<T>
    void appendInteger(T value) noexcept {
        appendUnsigned(static_cast<std::make_unsigned_t<T>>(value));
    }

    template <typename T>
        requires std::is_enum_v<T>
    void appendInteger(T value) noexcept {
        using Raw = std::underlying_type_t<T>;
        appendUnsigned(static_cast<std::make_unsigned_t<Raw>>(
            static_cast<Raw>(value)));
    }

    std::string hex() const {
        static constexpr char digits[] = "0123456789abcdef";
        std::string result(32, '0');
        const std::array<uint64_t, 2> words{left_, right_};
        size_t cursor = 0;
        for (const uint64_t word : words) {
            for (int shift = 60; shift >= 0; shift -= 4) {
                result[cursor++] = digits[(word >> shift) & 0x0fU];
            }
        }
        return result;
    }

private:
    template <typename T>
        requires std::is_unsigned_v<T>
    void appendUnsigned(T encoded) noexcept {
        std::array<uint8_t, sizeof(T)> bytes{};
        for (size_t index = 0; index < bytes.size(); ++index) {
            bytes[index] = static_cast<uint8_t>(encoded & 0xffU);
            if constexpr (sizeof(T) > 1) {
                encoded = static_cast<T>(encoded >> 8U);
            }
        }
        append(bytes);
    }

    void appendSeparator() noexcept {
        left_ ^= 0xffU;
        left_ *= kPrime;
        right_ ^= 0x5aU;
        right_ *= kPrime;
    }

    static constexpr uint64_t kPrime = 1099511628211ULL;
    uint64_t left_ = 14695981039346656037ULL;
    uint64_t right_ = 7809847782465536322ULL;
};

}  // namespace mosaic::core
