/*
 * Mosaic — Apple disk image and filesystem unpacker implementation fragment
 * Copyright (C) 2026 seregonwar and Mosaic contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 * Changelog:
 *   2026-08-27: Initial implementation.
 *   2026-08-28: Decode UDBZ/bzip2-compressed UDIF runs.
 *
 * Included only by AppleDiskUnpacker.cpp; kept separate to make the parser
 * audit surface small and format-specific.
 */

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

[[nodiscard]] bool zlibInflate(std::span<const std::byte> src, std::span<std::byte> dst) {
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

[[nodiscard]] bool adcInflate(std::span<const std::byte> src, std::span<std::byte> dst) {
    std::size_t in = 0, out = 0;
    while (in < src.size() && out < dst.size()) {
        const auto ctl = std::to_integer<unsigned char>(src[in++]);
        if (ctl & 0x80u) {
            const std::size_t len = (ctl & 0x7fu) + 1u;
            if (len > src.size() - in || len > dst.size() - out) return false;
            std::memcpy(dst.data() + out, src.data() + in, len); in += len; out += len;
        } else {
            std::size_t len = 0, distance = 0;
            if (ctl & 0x40u) {
                if (2 > src.size() - in) return false;
                len = ctl - 0x3cu;
                distance = (static_cast<std::size_t>(std::to_integer<unsigned char>(src[in])) << 8u) |
                           std::to_integer<unsigned char>(src[in + 1]);
                in += 2; ++distance;
            } else {
                if (in >= src.size()) return false;
                len = ((ctl >> 2u) & 0x0fu) + 3u;
                distance = (((ctl & 3u) << 8u) | std::to_integer<unsigned char>(src[in++])) + 1u;
            }
            if (distance == 0 || distance > out || len > dst.size() - out) return false;
            for (std::size_t i = 0; i < len; ++i) { dst[out] = dst[out - distance]; ++out; }
        }
    }
    return in == src.size() && out == dst.size();
}

[[nodiscard]] bool base64Decode(std::string_view text, std::vector<std::byte>& out) {
    static constexpr std::string_view alpha = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::uint32_t acc = 0; unsigned bits = 0; out.clear();
    for (char c : text) {
        if (c == '=' ) break;
        if (c == ' ' || c == '\n' || c == '\r' || c == '\t') continue;
        const auto pos = alpha.find(c); if (pos == std::string_view::npos) return false;
        acc = (acc << 6u) | static_cast<std::uint32_t>(pos); bits += 6;
        if (bits >= 8) { bits -= 8; out.push_back(static_cast<std::byte>((acc >> bits) & 0xffu)); }
    }
    return true;
}

struct UdifRun {
    std::uint32_t type = 0;
    std::uint64_t logical = 0;
    std::uint64_t length = 0;
    std::uint64_t compressed = 0;
    std::uint64_t compressedLength = 0;
};

[[nodiscard]] bool bzip2Inflate(std::span<const std::byte> src,
                                std::span<std::byte> dst) {
    if (src.empty() || dst.empty()) return src.empty() && dst.empty();
    const auto maxBuffer = static_cast<std::uint64_t>(
        std::numeric_limits<unsigned int>::max());
    if (src.size() > maxBuffer || dst.size() > maxBuffer) return false;

    unsigned int destinationLength = static_cast<unsigned int>(dst.size());
    const auto sourceLength = static_cast<unsigned int>(src.size());
    auto* source = const_cast<char*>(reinterpret_cast<const char*>(src.data()));
    auto* destination = reinterpret_cast<char*>(dst.data());
    const int result = BZ2_bzBuffToBuffDecompress(
        destination, &destinationLength, source, sourceLength, 0, 0);
    return result == BZ_OK && destinationLength == dst.size();
}

class UdifSource final : public Source {
public:
    UdifSource(Source& file, std::vector<UdifRun> runs, std::uint64_t size, std::size_t cacheCap)
        : file_(file), runs_(std::move(runs)), size_(size), cacheCap_(cacheCap) {
        std::sort(runs_.begin(), runs_.end(), [](const auto& a, const auto& b){ return a.logical < b.logical; });
    }
    [[nodiscard]] std::uint64_t size() const noexcept override { return size_; }

    [[nodiscard]] Status read(std::uint64_t off, std::span<std::byte> out) override {
        if (off > size_ || out.size() > size_ - off) return fail(ErrorCode::Bounds, "UDIF logical read exceeds image");
        std::size_t done = 0;
        while (done < out.size()) {
            const std::uint64_t at = off + done;
            auto it = std::upper_bound(runs_.begin(), runs_.end(), at, [](std::uint64_t v, const UdifRun& r){ return v < r.logical; });
            if (it == runs_.begin()) return fail(ErrorCode::Corrupt, "UDIF logical hole");
            --it;
            if (at < it->logical || at - it->logical >= it->length) return fail(ErrorCode::Corrupt, "UDIF logical hole");
            const std::size_t inside = static_cast<std::size_t>(at - it->logical);
            const std::size_t take = static_cast<std::size_t>(std::min<std::uint64_t>(out.size() - done, it->length - inside));
            auto st = copyRun(*it, inside, out.subspan(done, take)); if (!st) return st;
            done += take;
        }
        return Status::ok();
    }

private:
    [[nodiscard]] Status copyRun(const UdifRun& r, std::size_t inside, std::span<std::byte> out) {
        if (r.type == 0 || r.type == 2) { std::fill(out.begin(), out.end(), std::byte{0}); return Status::ok(); }
        if (r.type == 1) {
            std::uint64_t pos = 0; if (!checkedAdd(r.compressed, inside, pos)) return fail(ErrorCode::Bounds, "UDIF raw offset overflow");
            return file_.read(pos, out);
        }
        if (r.type != 0x80000004u && r.type != 0x80000005u &&
            r.type != 0x80000006u)
            return fail(ErrorCode::Unsupported, "UDIF compression run is not supported without external codecs");
        if (r.length > cacheCap_) return fail(ErrorCode::LimitExceeded, "UDIF compressed run exceeds cache cap");
        const auto idx = static_cast<std::size_t>(&r - runs_.data());
        if (!cacheIndex_ || *cacheIndex_ != idx) {
            if (r.compressedLength > cacheCap_) return fail(ErrorCode::LimitExceeded, "UDIF compressed payload exceeds cache cap");
            std::vector<std::byte> in(static_cast<std::size_t>(r.compressedLength));
            auto st = file_.read(r.compressed, in); if (!st) return st;
            cache_.assign(static_cast<std::size_t>(r.length), std::byte{0});
            const bool ok = r.type == 0x80000005u
                ? zlibInflate(in, cache_)
                : (r.type == 0x80000006u
                    ? bzip2Inflate(in, cache_)
                    : adcInflate(in, cache_));
            if (!ok) { cache_.clear(); cacheIndex_.reset(); return fail(ErrorCode::Corrupt, "UDIF compressed run failed validation"); }
            cacheIndex_ = idx;
        }
        if (inside > cache_.size() || out.size() > cache_.size() - inside) return fail(ErrorCode::Bounds, "UDIF cache read overflow");
        std::memcpy(out.data(), cache_.data() + inside, out.size());
        return Status::ok();
    }

    Source& file_;
    std::vector<UdifRun> runs_;
    std::uint64_t size_;
    std::size_t cacheCap_;
    std::vector<std::byte> cache_;
    std::optional<std::size_t> cacheIndex_;
};

[[nodiscard]] Status openUDIF(Source& file, std::size_t cacheCap, std::unique_ptr<Source>& out) {
    if (file.size() < 512) return fail(ErrorCode::InvalidFormat, "not UDIF");
    std::array<std::byte, 512> trailer{};
    auto st = file.read(file.size() - trailer.size(), trailer); if (!st) return st;
    if (loadBE<std::uint32_t>(trailer, 0) != kKoly) return fail(ErrorCode::InvalidFormat, "not UDIF");
    const auto dataForkOffset = loadBE<std::uint64_t>(trailer, 24);
    const auto xmlOffset = loadBE<std::uint64_t>(trailer, 216);
    const auto xmlLength = loadBE<std::uint64_t>(trailer, 224);
    const auto sectors = loadBE<std::uint64_t>(trailer, 492);
    std::uint64_t logicalSize = 0;
    if (!checkedMul(sectors, kSector, logicalSize)) return fail(ErrorCode::Bounds, "UDIF sector count overflow");
    if (xmlOffset > file.size() || xmlLength > file.size() - xmlOffset || xmlLength > 64u * 1024u * 1024u)
        return fail(ErrorCode::Bounds, "UDIF XML range invalid");
    std::vector<std::byte> xmlBytes(static_cast<std::size_t>(xmlLength));
    st = file.read(xmlOffset, xmlBytes); if (!st) return st;
    const std::string xml(reinterpret_cast<const char*>(xmlBytes.data()), xmlBytes.size());
    const auto key = xml.find("<key>blkx</key>"); if (key == std::string::npos) return fail(ErrorCode::Corrupt, "UDIF blkx array missing");
    const auto arr = xml.find("<array>", key); const auto end = arr == std::string::npos ? std::string::npos : xml.find("</array>", arr);
    if (arr == std::string::npos || end == std::string::npos) return fail(ErrorCode::Corrupt, "UDIF blkx array malformed");
    std::vector<UdifRun> runs;
    std::size_t p = arr;
    while (true) {
        const auto d0 = xml.find("<data>", p); if (d0 == std::string::npos || d0 >= end) break;
        const auto d1 = xml.find("</data>", d0); if (d1 == std::string::npos || d1 > end) return fail(ErrorCode::Corrupt, "UDIF blkx data malformed");
        std::vector<std::byte> mish;
        if (!base64Decode(std::string_view(xml).substr(d0 + 6, d1 - d0 - 6), mish) || mish.size() < 204 || loadBE<std::uint32_t>(mish, 0) != kMish)
            return fail(ErrorCode::Corrupt, "UDIF mish block invalid");
        const auto sectorBase = loadBE<std::uint64_t>(mish, 8);
        const auto dataOffset = loadBE<std::uint64_t>(mish, 24);
        const auto runCount = loadBE<std::uint32_t>(mish, 200);
        if (runCount > 1'000'000u || static_cast<std::uint64_t>(runCount) * 40u > mish.size() - 204u)
            return fail(ErrorCode::LimitExceeded, "UDIF run table invalid");
        for (std::uint32_t i = 0; i < runCount; ++i) {
            const std::size_t r = 204u + static_cast<std::size_t>(i) * 40u;
            const auto type = loadBE<std::uint32_t>(mish, r);
            if (type == 0xffffffffu || type == 0x7ffffffeu) continue;
            const auto sec = loadBE<std::uint64_t>(mish, r + 8);
            const auto cnt = loadBE<std::uint64_t>(mish, r + 16);
            const auto cOff = loadBE<std::uint64_t>(mish, r + 24);
            const auto cLen = loadBE<std::uint64_t>(mish, r + 32);
            std::uint64_t sumSec = 0, logical = 0, length = 0, comp = 0, t = 0;
            if (!checkedAdd(sectorBase, sec, sumSec) || !checkedMul(sumSec, kSector, logical) || !checkedMul(cnt, kSector, length) ||
                !checkedAdd(dataForkOffset, dataOffset, t) || !checkedAdd(t, cOff, comp))
                return fail(ErrorCode::Bounds, "UDIF run arithmetic overflow");
            if (logical > logicalSize || length > logicalSize - logical) return fail(ErrorCode::Bounds, "UDIF run exceeds logical image");
            if (type != 0 && type != 2 && (comp > file.size() || cLen > file.size() - comp)) return fail(ErrorCode::Bounds, "UDIF compressed run exceeds source");
            if (type == 1 && cLen < length) return fail(ErrorCode::Corrupt, "UDIF raw run shorter than logical run");
            runs.push_back({type, logical, length, comp, cLen});
        }
        p = d1 + 7;
    }
    if (runs.empty()) return fail(ErrorCode::Corrupt, "UDIF contains no data runs");
    out = std::make_unique<UdifSource>(file, std::move(runs), logicalSize, cacheCap);
    return Status::ok();
}
