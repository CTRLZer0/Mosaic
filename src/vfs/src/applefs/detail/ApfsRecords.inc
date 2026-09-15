/* APFS filesystem-record decoding. Included by Apfs.inc. */

struct ApfsInode {
    std::uint64_t parent = 0, privateId = 0, size = 0;
    std::uint16_t mode = 0;
};
struct ApfsDir {
    std::uint64_t parent = 0, child = 0;
    std::uint16_t flags = 0;
    std::string name;
};
struct ApfsExtent {
    std::uint64_t logical = 0, length = 0, paddr = 0;
};

[[nodiscard]] std::uint64_t inodeDstreamSize(std::span<const std::byte> v) {
    if (v.size() < 96)
        return 0;
    const auto n = loadLE<std::uint16_t>(v, 92), used = loadLE<std::uint16_t>(v, 94);
    const std::size_t table = 96;
    if (n > 128 || static_cast<std::size_t>(n) * 4u > v.size() - table)
        return 0;
    std::size_t data = table + n * 4u;
    std::uint64_t consumed = 0;
    for (std::uint16_t i = 0; i < n; ++i) {
        const auto e = table + i * 4u;
        const auto type = std::to_integer<unsigned char>(v[e]);
        const auto sz = loadLE<std::uint16_t>(v, e + 2);
        const auto aligned = (static_cast<std::uint64_t>(sz) + 7u) & ~7ull;
        if (data > v.size() || sz > v.size() - data)
            return 0;
        if (type == 8 && sz >= 8)
            return loadLE<std::uint64_t>(v, data);
        if (!checkedAdd(consumed, aligned, consumed) || consumed > used + 8ull)
            return 0;
        data += static_cast<std::size_t>(aligned);
    }
    return 0;
}

[[nodiscard]] std::string apfsDrecName(std::span<const std::byte> k) {
    if (k.size() < 10)
        return {};
    if (k.size() >= 12) {
        const auto packed = loadLE<std::uint32_t>(k, 8);
        const auto n = packed & 0x3ffu;
        if (n > 0 && n <= k.size() - 12) {
            std::size_t len = n;
            if (len && k[12 + len - 1] == std::byte{0})
                --len;
            return std::string(reinterpret_cast<const char*>(k.data() + 12), len);
        }
    }
    const auto n = loadLE<std::uint16_t>(k, 8);
    if (n > 0 && n <= k.size() - 10) {
        std::size_t len = n;
        if (len && k[10 + len - 1] == std::byte{0})
            --len;
        return std::string(reinterpret_cast<const char*>(k.data() + 10), len);
    }
    return {};
}
