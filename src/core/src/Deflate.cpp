/*
 * Mosaic ? bounded DEFLATE/zlib decoder implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/core/Deflate.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace mosaic::core {
namespace {

template <typename T>
[[nodiscard]] T loadLE(std::span<const std::byte> s, std::size_t off) noexcept {
    using U = std::make_unsigned_t<T>;
    if (off > s.size() || sizeof(T) > s.size() - off) return T{};
    U v = 0;
    for (std::size_t i = 0; i < sizeof(T); ++i)
        v |= static_cast<U>(std::to_integer<unsigned char>(s[off + i])) << (8u * i);
    return static_cast<T>(v);
}

template <typename T>
[[nodiscard]] T loadBE(std::span<const std::byte> s, std::size_t off) noexcept {
    using U = std::make_unsigned_t<T>;
    if (off > s.size() || sizeof(T) > s.size() - off) return T{};
    U v = 0;
    for (std::size_t i = 0; i < sizeof(T); ++i)
        v = static_cast<U>((v << 8u) | std::to_integer<unsigned char>(s[off + i]));
    return static_cast<T>(v);
}

struct BitReader {
    std::span<const std::byte> data;
    std::size_t byte = 0;
    unsigned bit = 0;

    [[nodiscard]] bool bits(unsigned n, std::uint32_t& out) noexcept {
        if (n > 24) return false;
        out = 0;
        for (unsigned i = 0; i < n; ++i) {
            if (byte >= data.size()) return false;
            const auto b = std::to_integer<unsigned char>(data[byte]);
            out |= static_cast<std::uint32_t>((b >> bit) & 1u) << i;
            if (++bit == 8) { bit = 0; ++byte; }
        }
        return true;
    }
    void align() noexcept { if (bit) { bit = 0; ++byte; } }
};

struct Huffman {
    std::array<std::uint16_t, 16> count{};
    std::array<std::uint16_t, 288> symbol{};
    std::size_t symbols = 0;

    [[nodiscard]] bool build(std::span<const std::uint8_t> lengths) noexcept {
        count.fill(0); symbols = lengths.size();
        if (symbols > symbol.size()) return false;
        for (auto l : lengths) { if (l > 15) return false; ++count[l]; }
        std::array<std::uint16_t, 16> offs{};
        for (unsigned len = 1; len < 15; ++len) offs[len + 1] = static_cast<std::uint16_t>(offs[len] + count[len]);
        for (std::size_t s = 0; s < lengths.size(); ++s) if (lengths[s]) symbol[offs[lengths[s]]++] = static_cast<std::uint16_t>(s);
        return true;
    }

    [[nodiscard]] bool decode(BitReader& br, std::uint16_t& sym) const noexcept {
        std::uint32_t code = 0, first = 0, index = 0, b = 0;
        for (unsigned len = 1; len <= 15; ++len) {
            if (!br.bits(1, b)) return false;
            code |= b;
            const auto cnt = count[len];
            if (code < first + cnt) {
                const auto at = index + (code - first);
                if (at >= symbols) return false;
                sym = symbol[at];
                return true;
            }
            index += cnt;
            first = (first + cnt) << 1u;
            code <<= 1u;
        }
        return false;
    }
};

[[nodiscard]] bool inflateDeflate(std::span<const std::byte> src, std::span<std::byte> dst, std::size_t& written) {
    static constexpr std::uint16_t lenBase[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
    static constexpr std::uint8_t lenExtra[29] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
    static constexpr std::uint16_t distBase[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
    static constexpr std::uint8_t distExtra[30] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
    BitReader br{src}; written = 0;
    bool final = false;
    while (!final) {
        std::uint32_t f = 0, type = 0;
        if (!br.bits(1, f) || !br.bits(2, type)) return false;
        final = f != 0;
        if (type == 0) {
            br.align();
            if (br.byte > src.size() || 4 > src.size() - br.byte) return false;
            const auto len = loadLE<std::uint16_t>(src, br.byte);
            const auto nlen = loadLE<std::uint16_t>(src, br.byte + 2);
            br.byte += 4;
            if (static_cast<std::uint16_t>(~len) != nlen) return false;
            if (br.byte > src.size() || len > src.size() - br.byte || written > dst.size() || len > dst.size() - written) return false;
            std::memcpy(dst.data() + written, src.data() + br.byte, len);
            br.byte += len; written += len;
            continue;
        }
        if (type == 3) return false;
        Huffman lit, dist;
        std::array<std::uint8_t, 288> ll{};
        std::array<std::uint8_t, 32> dd{};
        if (type == 1) {
            for (unsigned i = 0; i <= 143; ++i) ll[i] = 8;
            for (unsigned i = 144; i <= 255; ++i) ll[i] = 9;
            for (unsigned i = 256; i <= 279; ++i) ll[i] = 7;
            for (unsigned i = 280; i <= 287; ++i) ll[i] = 8;
            dd.fill(5);
            if (!lit.build(ll) || !dist.build(dd)) return false;
        } else {
            std::uint32_t x = 0;
            if (!br.bits(5, x)) return false;
            const unsigned hlit = x + 257;
            if (!br.bits(5, x)) return false;
            const unsigned hdist = x + 1;
            if (!br.bits(4, x)) return false;
            const unsigned hclen = x + 4;
            if (hlit > 286 || hdist > 32) return false;
            static constexpr unsigned order[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
            std::array<std::uint8_t, 19> cl{};
            for (unsigned i = 0; i < hclen; ++i) { if (!br.bits(3, x)) return false; cl[order[i]] = static_cast<std::uint8_t>(x); }
            Huffman ch; if (!ch.build(cl)) return false;
            std::array<std::uint8_t, 320> all{}; unsigned at = 0;
            while (at < hlit + hdist) {
                std::uint16_t sym = 0; if (!ch.decode(br, sym)) return false;
                if (sym <= 15) { all[at++] = static_cast<std::uint8_t>(sym); continue; }
                unsigned repeat = 0; std::uint8_t val = 0;
                if (sym == 16) { if (at == 0 || !br.bits(2, x)) return false; repeat = x + 3; val = all[at - 1]; }
                else if (sym == 17) { if (!br.bits(3, x)) return false; repeat = x + 3; }
                else if (sym == 18) { if (!br.bits(7, x)) return false; repeat = x + 11; }
                else return false;
                if (repeat > hlit + hdist - at) return false;
                while (repeat--) all[at++] = val;
            }
            std::copy_n(all.begin(), hlit, ll.begin());
            std::copy_n(all.begin() + hlit, hdist, dd.begin());
            if (!lit.build(std::span<const std::uint8_t>(ll.data(), hlit)) || !dist.build(std::span<const std::uint8_t>(dd.data(), hdist))) return false;
        }
        for (;;) {
            std::uint16_t sym = 0; if (!lit.decode(br, sym)) return false;
            if (sym < 256) { if (written >= dst.size()) return false; dst[written++] = static_cast<std::byte>(sym); continue; }
            if (sym == 256) break;
            if (sym < 257 || sym > 285) return false;
            const auto li = static_cast<unsigned>(sym - 257);
            std::uint32_t ex = 0; if (lenExtra[li] && !br.bits(lenExtra[li], ex)) return false;
            std::size_t len = lenBase[li] + ex;
            std::uint16_t ds = 0; if (!dist.decode(br, ds) || ds >= 30) return false;
            ex = 0; if (distExtra[ds] && !br.bits(distExtra[ds], ex)) return false;
            const std::size_t distance = distBase[ds] + ex;
            if (distance == 0 || distance > written || len > dst.size() - written) return false;
            for (std::size_t i = 0; i < len; ++i) { dst[written] = dst[written - distance]; ++written; }
        }
    }
    return true;
}

} // namespace

bool inflateZlibExact(std::span<const std::byte> src, std::span<std::byte> dst) noexcept {
    if (src.size() < 6) return false;
    const auto cmf = std::to_integer<unsigned char>(src[0]);
    const auto flg = std::to_integer<unsigned char>(src[1]);
    if ((cmf & 0x0f) != 8 || ((cmf << 8) + flg) % 31 != 0 || (flg & 0x20)) return false;
    std::size_t written = 0;
    if (!inflateDeflate(src.subspan(2, src.size() - 6), dst, written) || written != dst.size()) return false;
    std::uint32_t a = 1, b = 0;
    for (auto by : dst) { a = (a + std::to_integer<unsigned char>(by)) % 65521u; b = (b + a) % 65521u; }
    const std::uint32_t got = (b << 16u) | a;
    return got == loadBE<std::uint32_t>(src, src.size() - 4);
}


} // namespace mosaic::core
