/* APFS B-tree and object-map parsing. Included by Apfs.inc. */

struct ApfsEntryView {
    std::span<const std::byte> key, value;
};
struct BTreeLayout {
    std::uint32_t keySize = 0, valSize = 0;
    bool fixed = false;
};

// APFS reserves object ID 1 as the parent sentinel for the root directory.
// The visible root directory itself is object ID 2; both IDs occur in valid
// directory records, so treating only ID 2 as a chain terminator rejects the
// volume's private metadata namespace.
constexpr std::uint64_t kApfsRootParentId = 1;
constexpr std::uint64_t kApfsRootDirectoryId = 2;

[[nodiscard]] Status parseBtreeNode(std::span<const std::byte> b, BTreeLayout inherited,
                                    std::vector<ApfsEntryView>& out, BTreeLayout& layout,
                                    bool& leaf) {
    if (b.size() < 96)
        return fail(ErrorCode::Corrupt, "APFS B-tree node too small");
    const auto flags = loadLE<std::uint16_t>(b, 32);
    leaf = (flags & 2u) != 0;
    layout = inherited;
    layout.fixed = (flags & 4u) != 0;
    const auto n = loadLE<std::uint32_t>(b, 36);
    const auto toff = loadLE<std::uint16_t>(b, 40), tlen = loadLE<std::uint16_t>(b, 42);
    if (n > b.size() / 4)
        return fail(ErrorCode::LimitExceeded, "APFS B-tree key count invalid");
    const bool root = (flags & 1u) != 0;
    if (root) {
        if (b.size() < 40)
            return fail(ErrorCode::Corrupt, "APFS root footer missing");
        const auto foot = b.size() - 40;
        layout.keySize = loadLE<std::uint32_t>(b, foot + 8);
        layout.valSize = loadLE<std::uint32_t>(b, foot + 12);
        if (layout.fixed && (layout.keySize > std::numeric_limits<std::uint16_t>::max() ||
                             layout.valSize > std::numeric_limits<std::uint16_t>::max()))
            return fail(ErrorCode::Corrupt, "APFS fixed B-tree record size exceeds node encoding");
    }
    const std::size_t toc = 56u + toff;
    if (toc > b.size() || tlen > b.size() - toc)
        return fail(ErrorCode::Bounds, "APFS B-tree TOC invalid");
    const std::size_t keyBase = toc + tlen;
    const std::size_t valBase = root ? b.size() - 40 : b.size();
    out.clear();
    out.reserve(n);
    const std::size_t es = layout.fixed ? 4 : 8;
    if (static_cast<std::uint64_t>(n) * es > tlen)
        return fail(ErrorCode::Corrupt, "APFS B-tree TOC too short");
    for (std::uint32_t i = 0; i < n; ++i) {
        const auto e = toc + i * es;
        const auto ko = loadLE<std::uint16_t>(b, e);
        std::uint16_t kl = layout.fixed ? static_cast<std::uint16_t>(layout.keySize)
                                        : loadLE<std::uint16_t>(b, e + 2);
        const auto vo = loadLE<std::uint16_t>(b, e + (layout.fixed ? 2 : 4));
        std::uint16_t vl = layout.fixed ? static_cast<std::uint16_t>(leaf ? layout.valSize : 8)
                                        : loadLE<std::uint16_t>(b, e + 6);
        if (keyBase > b.size() || ko > b.size() - keyBase || kl > b.size() - (keyBase + ko) ||
            vo > valBase || vl > valBase - vo)
            return fail(ErrorCode::Bounds, "APFS B-tree entry invalid");
        const auto vs = valBase - vo;
        if (vl > vs)
            return fail(ErrorCode::Bounds, "APFS reversed value offset invalid");
        out.push_back({b.subspan(keyBase + ko, kl), b.subspan(vs, vl)});
    }
    return Status::ok();
}

struct ApfsContext {
    Source& src;
    std::uint32_t bs = 4096;
    std::uint64_t xid = 0;
    std::uint64_t omapTree = 0;
    std::size_t maxDepth = 64;
};

[[nodiscard]] Status readBlock(ApfsContext& c, std::uint64_t p, std::vector<std::byte>& b) {
    std::uint64_t o = 0;
    if (!checkedMul(p, c.bs, o) || o > c.src.size() || c.bs > c.src.size() - o)
        return fail(ErrorCode::Bounds, "APFS block address invalid");
    b.resize(c.bs);
    return c.src.read(o, b);
}

[[nodiscard]] Status omapResolve(ApfsContext& c, std::uint64_t oid, std::uint64_t& paddr) {
    std::uint64_t nodeP = c.omapTree;
    BTreeLayout lay{16, 16, true};
    for (std::size_t depth = 0; depth < c.maxDepth; ++depth) {
        std::vector<std::byte> b;
        auto st = readBlock(c, nodeP, b);
        if (!st)
            return st;
        std::vector<ApfsEntryView> es;
        bool leaf = false;
        BTreeLayout got;
        st = parseBtreeNode(b, lay, es, got, leaf);
        if (!st)
            return st;
        lay = got;
        if (es.empty())
            return fail(ErrorCode::Corrupt, "APFS omap node empty");
        if (leaf) {
            bool found = false;
            std::uint64_t bestX = 0, bestP = 0;
            for (auto& e : es) {
                if (e.key.size() < 16 || e.value.size() < 16)
                    continue;
                const auto o = loadLE<std::uint64_t>(e.key, 0), x = loadLE<std::uint64_t>(e.key, 8);
                if (o == oid && x <= c.xid && (!found || x >= bestX)) {
                    const auto flags = loadLE<std::uint32_t>(e.value, 0);
                    if (flags & 1u)
                        continue;
                    bestX = x;
                    bestP = loadLE<std::uint64_t>(e.value, 8);
                    found = true;
                }
            }
            if (!found)
                return fail(ErrorCode::Corrupt, "APFS object not present in object map");
            paddr = bestP;
            return Status::ok();
        }
        std::size_t chosen = 0;
        bool have = false;
        for (std::size_t i = 0; i < es.size(); ++i) {
            if (es[i].key.size() < 16)
                continue;
            const auto o = loadLE<std::uint64_t>(es[i].key, 0),
                       x = loadLE<std::uint64_t>(es[i].key, 8);
            if (o < oid || (o == oid && x <= c.xid)) {
                chosen = i;
                have = true;
            } else
                break;
        }
        if (!have)
            chosen = 0;
        if (es[chosen].value.size() < 8)
            return fail(ErrorCode::Corrupt, "APFS omap child missing");
        nodeP = loadLE<std::uint64_t>(es[chosen].value, 0);
    }
    return fail(ErrorCode::LimitExceeded, "APFS omap depth cap exceeded");
}
