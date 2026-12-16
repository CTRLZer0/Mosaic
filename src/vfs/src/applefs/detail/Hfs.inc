/*
 * Mosaic — Apple disk image and filesystem unpacker implementation fragment
 * Copyright (C) 2026 seregonwar and Mosaic contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 * Changelog: 2026-08-27 initial implementation.
 *
 * Included only by AppleDiskUnpacker.cpp; kept separate to make the parser
 * audit surface small and format-specific.
 *
 * Changelog: 2026-12-16 skip symlinks that escape the extraction root.
 */

struct HfsFork {
    std::uint64_t logical = 0;
    std::array<std::pair<std::uint32_t, std::uint32_t>, 8> ext{};
};
[[nodiscard]] HfsFork hfsFork(std::span<const std::byte> b, std::size_t off) {
    HfsFork f;
    f.logical = loadBE<std::uint64_t>(b, off);
    for (std::size_t i = 0; i < 8; ++i)
        f.ext[i] = {loadBE<std::uint32_t>(b, off + 16 + i * 8),
                    loadBE<std::uint32_t>(b, off + 20 + i * 8)};
    return f;
}

struct HfsEntry {
    std::uint32_t id = 0, parent = 0;
    bool dir = false, symlink = false;
    std::string name;
    HfsFork data;
};

[[nodiscard]] bool isHfsPrivateMetadataName(std::string_view name) {
    return name.find("HFS+ Private Directory Data") != std::string_view::npos ||
           name.find("HFS+ Private Data") != std::string_view::npos;
}

[[nodiscard]] std::string hfsName(std::span<const std::byte> key, std::size_t off) {
    const auto n = std::min<std::uint16_t>(loadBE<std::uint16_t>(key, off), 255);
    std::string s;
    s.reserve(n);
    for (std::uint16_t i = 0; i < n && off + 2 + i * 2 + 1 < key.size(); ++i) {
        const auto cp = loadBE<std::uint16_t>(key, off + 2 + i * 2);
        if (cp >= 0x20 && cp < 0x7f)
            s.push_back(static_cast<char>(cp));
        else if (cp < 0x800) {
            s.push_back(static_cast<char>(0xc0 | (cp >> 6)));
            s.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
        } else {
            s.push_back(static_cast<char>(0xe0 | (cp >> 12)));
            s.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
            s.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
        }
    }
    return s;
}

[[nodiscard]] Status unpackHfs(Source& src, const std::filesystem::path& dest, OutputRoot& output,
                               const UnpackOptions& opt, UnpackReport& rep) {
    std::array<std::byte, 512> vh{};
    auto st = src.read(1024, vh);
    if (!st)
        return st;
    const auto sig = loadBE<std::uint16_t>(vh, 0);
    if (sig != 0x482b && sig != 0x4858)
        return fail(ErrorCode::InvalidFormat, "HFS+ volume header missing");
    const auto blockSize = loadBE<std::uint32_t>(vh, 40);
    if (blockSize < 512 || blockSize > 1024 * 1024 || !std::has_single_bit(blockSize))
        return fail(ErrorCode::Corrupt, "HFS+ block size invalid");
    const auto catalog = hfsFork(vh, 272);
    std::vector<std::pair<std::uint64_t, std::uint64_t>> catRanges;
    for (auto [start, count] : catalog.ext)
        if (count) {
            std::uint64_t o = 0, l = 0;
            if (!checkedMul(start, blockSize, o) || !checkedMul(count, blockSize, l) ||
                o > src.size() || l > src.size() - o)
                return fail(ErrorCode::Bounds, "HFS+ catalog extent invalid");
            catRanges.push_back({o, l});
        }
    if (catRanges.empty())
        return fail(ErrorCode::Corrupt, "HFS+ catalog has no primary extents");
    // Catalog nodes are addressed in the concatenated catalog fork. A small helper
    // performs cross-extent reads without materializing the B-tree in memory.
    auto catRead = [&](std::uint64_t off, std::span<std::byte> out) -> Status {
        if (off > catalog.logical || out.size() > catalog.logical - off)
            return fail(ErrorCode::Bounds, "HFS+ catalog read exceeds fork");
        std::size_t done = 0;
        std::uint64_t cursor = off;
        for (auto [ro, rl] : catRanges) {
            if (cursor >= rl) {
                cursor -= rl;
                continue;
            }
            const auto n =
                static_cast<std::size_t>(std::min<std::uint64_t>(out.size() - done, rl - cursor));
            auto q = src.read(ro + cursor, out.subspan(done, n));
            if (!q)
                return q;
            done += n;
            cursor = 0;
            if (done == out.size())
                return Status::ok();
        }
        return fail(ErrorCode::Unsupported, "HFS+ catalog uses overflow extents");
    };
    std::array<std::byte, 512> first{};
    st = catRead(0, first);
    if (!st)
        return st;
    const auto nodeSize = loadBE<std::uint16_t>(first, 14 + 18);
    if (nodeSize < 512 || !std::has_single_bit(nodeSize))
        return fail(ErrorCode::Corrupt, "HFS+ catalog node size invalid");
    const auto totalNodes = loadBE<std::uint32_t>(first, 14 + 22);
    if (totalNodes == 0 || totalNodes > opt.maxRecords)
        return fail(ErrorCode::LimitExceeded, "HFS+ catalog node count exceeds cap");
    std::vector<HfsEntry> entries;
    entries.reserve(std::min<std::uint32_t>(totalNodes * 4u, 100000u));
    std::size_t parsedRecords = 0;
    std::vector<std::byte> node(nodeSize);
    for (std::uint32_t ni = 0; ni < totalNodes; ++ni) {
        std::uint64_t no = 0;
        if (!checkedMul(ni, nodeSize, no) || no > catalog.logical ||
            nodeSize > catalog.logical - no)
            break;
        st = catRead(no, node);
        if (!st)
            return st;
        const auto kind = static_cast<std::int8_t>(std::to_integer<unsigned char>(node[8]));
        if (kind != -1)
            continue;
        const auto recs = loadBE<std::uint16_t>(node, 10);
        if (recs > nodeSize / 2)
            return fail(ErrorCode::Corrupt, "HFS+ catalog record count invalid");
        for (std::uint16_t ri = 0; ri < recs; ++ri) {
            const std::size_t p = nodeSize - 2u * (ri + 1u);
            if (p + 2 > node.size())
                return fail(ErrorCode::Corrupt, "HFS+ record offset table invalid");
            const auto ro = loadBE<std::uint16_t>(node, p);
            if (ro < 14 || static_cast<std::size_t>(ro) + 8u > node.size())
                continue;
            const auto keyLen = loadBE<std::uint16_t>(node, ro);
            if (keyLen < 6 || static_cast<std::size_t>(ro) + 2u + keyLen > node.size())
                continue;
            const auto parent = loadBE<std::uint32_t>(node, ro + 2);
            const auto name = hfsName(node, ro + 6);
            std::size_t data = ro + 2u + keyLen;
            if (data & 1u)
                ++data;
            if (data + 2 > node.size())
                continue;
            const auto type = loadBE<std::uint16_t>(node, data);
            HfsEntry e;
            e.parent = parent;
            e.name = name;
            if (type == 1 && data + 12 <= node.size()) {
                e.dir = true;
                e.id = loadBE<std::uint32_t>(node, data + 8);
            } else if (type == 2 && data + 168 <= node.size()) {
                e.id = loadBE<std::uint32_t>(node, data + 8);
                e.data = hfsFork(node, data + 88);
                const auto mode = loadBE<std::uint16_t>(node, data + 42);
                e.symlink = (mode & 0170000u) == 0120000u;
            } else
                continue;
            if (++parsedRecords > opt.maxRecords)
                return fail(ErrorCode::LimitExceeded, "HFS+ record cap exceeded");
            entries.push_back(std::move(e));
        }
    }
    rep.directories = 0;
    rep.files = 0;
    std::unordered_map<std::uint32_t, const HfsEntry*> byId;
    for (const auto& e : entries)
        if (e.id)
            byId[e.id] = &e;
    auto pathFor = [&](const HfsEntry& e, std::filesystem::path& p) -> Status {
        std::vector<std::string> comps;
        const HfsEntry* cur = &e;
        for (std::size_t depth = 0; depth < opt.maxPathDepth; ++depth) {
            if (!safeComponent(cur->name))
                return fail(ErrorCode::UnsafePath, "unsafe HFS+ path component");
            comps.push_back(cur->name);
            if (cur->parent == 2)
                break;
            auto it = byId.find(cur->parent);
            if (it == byId.end() || !it->second->dir)
                return fail(ErrorCode::Corrupt, "HFS+ parent chain broken");
            cur = it->second;
            if (depth + 1 == opt.maxPathDepth)
                return fail(ErrorCode::LimitExceeded, "HFS+ path depth cap exceeded");
        }
        p = dest;
        for (auto it = comps.rbegin(); it != comps.rend(); ++it)
            p /= *it;
        return Status::ok();
    };
    auto isPrivateMetadataEntry = [&](const HfsEntry& entry) {
        const HfsEntry* current = &entry;
        for (std::size_t depth = 0; depth < opt.maxPathDepth; ++depth) {
            if (isHfsPrivateMetadataName(current->name))
                return true;
            if (current->parent == 2)
                return false;
            const auto parent = byId.find(current->parent);
            if (parent == byId.end() || !parent->second->dir)
                return false;
            current = parent->second;
        }
        return false;
    };
    std::uint64_t totalBytes = 0;
    for (const auto& e : entries) {
        if (e.dir || isPrivateMetadataEntry(e))
            continue;
        if (!checkedAdd(totalBytes, e.data.logical, totalBytes)) {
            return fail(ErrorCode::Bounds, "HFS+ file size total overflow");
        }
    }
    if (opt.progress)
        opt.progress(0, totalBytes);
    std::error_code ec;
    std::filesystem::create_directories(dest, ec);
    if (ec)
        return fail(ErrorCode::Io, "cannot create destination");
    for (const auto& e : entries) {
        if (e.id == 2 || e.name.empty() || isPrivateMetadataEntry(e))
            continue;
        std::filesystem::path p;
        st = pathFor(e, p);
        if (!st)
            return st;
        if (e.dir) {
            st = output.ensureDirectory(p);
            if (!st)
                return st;
            ++rep.directories;
            continue;
        }
        std::vector<std::pair<std::uint64_t, std::uint64_t>> ranges;
        for (auto [start, count] : e.data.ext)
            if (count) {
                std::uint64_t o = 0, l = 0;
                if (!checkedMul(start, blockSize, o) || !checkedMul(count, blockSize, l) ||
                    o > src.size() || l > src.size() - o)
                    return fail(ErrorCode::Bounds, "HFS+ file extent invalid");
                ranges.push_back({o, l});
            }
        if (e.symlink) {
            if (e.data.logical > 4096)
                return fail(ErrorCode::LimitExceeded, "HFS+ symlink target too large");
            std::vector<std::byte> b(static_cast<std::size_t>(e.data.logical));
            std::size_t done = 0;
            for (auto [o, l] : ranges) {
                const auto n =
                    static_cast<std::size_t>(std::min<std::uint64_t>(l, b.size() - done));
                if (n) {
                    st = src.read(o, std::span<std::byte>(b.data() + done, n));
                    if (!st)
                        return st;
                    done += n;
                }
                if (done == b.size())
                    break;
            }
            if (done != b.size())
                return fail(ErrorCode::Unsupported, "HFS+ symlink uses overflow extents");
            std::string target(reinterpret_cast<char*>(b.data()), b.size());
            if (target.find('\0') != std::string::npos)
                return fail(ErrorCode::UnsafePath, "HFS+ symlink contains NUL");
            if (!output.isSafeSymlinkTarget(p, target)) {
                rep.warnings.push_back("HFS+ symlink target escapes output root; skipped: " +
                                       p.filename().string());
                continue;
            }
            st = output.createSymlink(p, target, opt.overwrite);
            if (!st)
                return st;
            ++rep.symlinks;
            continue;
        }
        st = writeFile(output, p, src, ranges, e.data.logical, totalBytes, opt, rep);
        if (!st)
            return st;
    }
    if (opt.progress)
        opt.progress(totalBytes, totalBytes);
    return Status::ok();
}
