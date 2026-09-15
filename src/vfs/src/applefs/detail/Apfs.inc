/*
 * Mosaic — Apple disk image and filesystem unpacker implementation fragment
 * Copyright (C) 2026 seregonwar and Mosaic contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 * Changelog: 2026-08-27 initial implementation.
 *
 * Included only by AppleDiskUnpacker.cpp; kept separate to make the parser
 * audit surface small and format-specific.
 */

#include "ApfsBTree.inc"
#include "ApfsRecords.inc"

[[nodiscard]] Status unpackApfs(Source& src, const std::filesystem::path& dest, OutputRoot& output,
                                const UnpackOptions& opt, UnpackReport& rep) {
    std::array<std::byte, 4096> first{};
    auto st = src.read(0, first);
    if (!st)
        return st;
    if (loadLE<std::uint32_t>(first, 32) != kNXSB)
        return fail(ErrorCode::InvalidFormat, "APFS container magic missing");
    const auto bs = loadLE<std::uint32_t>(first, 36);
    if (bs < 4096 || bs > 65536 || !std::has_single_bit(bs))
        return fail(ErrorCode::Corrupt, "APFS block size invalid");
    std::vector<std::byte> nx(bs);
    st = src.read(0, nx);
    if (!st)
        return st;
    std::uint64_t xid = loadLE<std::uint64_t>(nx, 16);
    const auto descBlocks = loadLE<std::uint32_t>(nx, 104) & 0x7fffffffu;
    const auto descBase = loadLE<std::uint64_t>(nx, 112);
    if (descBlocks && descBlocks <= 4096) {
        for (std::uint32_t i = 0; i < descBlocks; ++i) {
            std::uint64_t p = 0;
            if (!checkedAdd(descBase, i, p))
                break;
            ApfsContext tmp{src, bs, xid, 0, opt.maxTreeDepth};
            std::vector<std::byte> b;
            const auto checkpointRead = readBlock(tmp, p, b);
            if (checkpointRead && b.size() >= 40 && loadLE<std::uint32_t>(b, 32) == kNXSB &&
                loadLE<std::uint64_t>(b, 16) >= xid) {
                nx = std::move(b);
                xid = loadLE<std::uint64_t>(nx, 16);
            }
        }
    }
    const auto omapOid = loadLE<std::uint64_t>(nx, 160);
    const auto maxfs = std::min<std::uint32_t>(loadLE<std::uint32_t>(nx, 180), 100u);
    if (!omapOid || !maxfs)
        return fail(ErrorCode::Corrupt, "APFS container has no object map or volumes");
    ApfsContext container{src, bs, xid, 0, opt.maxTreeDepth};
    std::vector<std::byte> om;
    st = readBlock(container, omapOid, om);
    if (!st)
        return st;
    if (om.size() < 64)
        return fail(ErrorCode::Corrupt, "APFS object map object too small");
    container.omapTree = loadLE<std::uint64_t>(om, 48);
    if (!container.omapTree)
        return fail(ErrorCode::Corrupt, "APFS object map tree missing");
    std::uint64_t volP = 0;
    for (std::uint32_t i = 0; i < maxfs; ++i) {
        const auto vo = loadLE<std::uint64_t>(nx, 184u + i * 8u);
        if (!vo)
            continue;
        st = omapResolve(container, vo, volP);
        if (st)
            break;
    }
    if (!st)
        return st;
    std::vector<std::byte> vol;
    st = readBlock(container, volP, vol);
    if (!st)
        return st;
    if (loadLE<std::uint32_t>(vol, 32) != kAPSB)
        return fail(ErrorCode::Corrupt, "APFS volume superblock missing");
    const auto fsFlags = loadLE<std::uint64_t>(vol, 256);
    if (fsFlags & 1ull)
        return fail(ErrorCode::Unsupported, "encrypted APFS volumes are not supported");
    const auto volOmapOid = loadLE<std::uint64_t>(vol, 128),
               rootOid = loadLE<std::uint64_t>(vol, 136);
    const auto volXid = loadLE<std::uint64_t>(vol, 16);
    if (!volOmapOid || !rootOid)
        return fail(ErrorCode::Corrupt, "APFS volume roots missing");
    ApfsContext vc{src, bs, volXid, 0, opt.maxTreeDepth};
    st = readBlock(vc, volOmapOid, om);
    if (!st)
        return st;
    vc.omapTree = loadLE<std::uint64_t>(om, 48);
    std::uint64_t rootP = 0;
    st = omapResolve(vc, rootOid, rootP);
    if (!st)
        return st;
    std::unordered_map<std::uint64_t, ApfsInode> inodes;
    std::vector<ApfsDir> dirs;
    std::unordered_map<std::uint64_t, std::vector<ApfsExtent>> extents;
    std::size_t records = 0;
    BTreeLayout layout{};
    std::function<Status(std::uint64_t, std::size_t, BTreeLayout)> walk =
        [&](std::uint64_t p, std::size_t depth, BTreeLayout inherited) -> Status {
        if (depth >= opt.maxTreeDepth)
            return fail(ErrorCode::LimitExceeded, "APFS fs-tree depth cap exceeded");
        std::vector<std::byte> b;
        auto q = readBlock(vc, p, b);
        if (!q)
            return q;
        std::vector<ApfsEntryView> es;
        bool leaf = false;
        BTreeLayout got;
        q = parseBtreeNode(b, inherited, es, got, leaf);
        if (!q)
            return q;
        if (!leaf) {
            for (auto& e : es) {
                if (e.value.size() < 8)
                    return fail(ErrorCode::Corrupt, "APFS fs-tree child missing");
                const auto childOid = loadLE<std::uint64_t>(e.value, 0);
                std::uint64_t cp = 0;
                q = omapResolve(vc, childOid, cp);
                if (!q)
                    return q;
                q = walk(cp, depth + 1, got);
                if (!q)
                    return q;
            }
            return Status::ok();
        }
        for (auto& e : es) {
            if (++records > opt.maxRecords)
                return fail(ErrorCode::LimitExceeded, "APFS record cap exceeded");
            if (e.key.size() < 8)
                continue;
            const auto raw = loadLE<std::uint64_t>(e.key, 0), oid = raw & kApfsOidMask,
                       type = raw >> kApfsTypeShift;
            if (type == 3 && e.value.size() >= 92) {
                ApfsInode in;
                in.parent = loadLE<std::uint64_t>(e.value, 0);
                in.privateId = loadLE<std::uint64_t>(e.value, 8);
                in.mode = loadLE<std::uint16_t>(e.value, 80);
                in.size = inodeDstreamSize(e.value);
                inodes[oid] = in;
            } else if (type == 9 && e.value.size() >= 18) {
                auto name = apfsDrecName(e.key);
                if (!name.empty())
                    dirs.push_back({oid, loadLE<std::uint64_t>(e.value, 0),
                                    loadLE<std::uint16_t>(e.value, 16), std::move(name)});
            } else if (type == 8 && e.key.size() >= 16 && e.value.size() >= 24) {
                const auto logical = loadLE<std::uint64_t>(e.key, 8),
                           lf = loadLE<std::uint64_t>(e.value, 0);
                const auto len = lf & 0x00ffffffffffffffull;
                const auto pa = loadLE<std::uint64_t>(e.value, 8);
                if (len)
                    extents[oid].push_back({logical, len, pa});
            }
        }
        return Status::ok();
    };
    st = walk(rootP, 0, layout);
    if (!st)
        return st;
    std::unordered_map<std::uint64_t, const ApfsDir*> directoryByChild;
    for (const auto& d : dirs) {
        if (d.child == kApfsRootDirectoryId)
            continue;
        const auto inode = inodes.find(d.child);
        const std::uint16_t mode = inode == inodes.end() ? 0 : inode->second.mode;
        const bool isDirectory = (d.flags & 0x0f) == 4 || (mode & 0170000u) == 0040000u;
        if (!isDirectory)
            continue;
        if (!directoryByChild.emplace(d.child, &d).second)
            return fail(ErrorCode::Corrupt, "APFS directory has multiple parent records");
    }
    auto isPrivateNamespace = [&](const ApfsDir& entry) {
        std::uint64_t parent = entry.parent;
        for (std::size_t dep = 0; dep < opt.maxPathDepth; ++dep) {
            if (parent == kApfsRootParentId)
                return true;
            if (parent == kApfsRootDirectoryId)
                return false;
            const auto it = directoryByChild.find(parent);
            if (it == directoryByChild.end())
                return false;
            parent = it->second->parent;
        }
        return false;
    };
    std::uint64_t totalBytes = 0;
    for (const auto& d : dirs) {
        if (d.child == kApfsRootDirectoryId || d.name.empty() || isPrivateNamespace(d))
            continue;
        const auto inode = inodes.find(d.child);
        if (inode == inodes.end() || (inode->second.mode & 0170000u) != 0100000u)
            continue;
        if (!checkedAdd(totalBytes, inode->second.size, totalBytes))
            return fail(ErrorCode::Bounds, "APFS file size total overflow");
    }
    if (opt.progress)
        opt.progress(0, totalBytes);
    std::error_code ec;
    std::filesystem::create_directories(dest, ec);
    if (ec)
        return fail(ErrorCode::Io, "cannot create APFS destination");
    auto pathFor = [&](const ApfsDir& entry, std::filesystem::path& p) -> Status {
        std::vector<std::string> components;
        const ApfsDir* current = &entry;
        for (std::size_t dep = 0; dep < opt.maxPathDepth; ++dep) {
            if (!safeComponent(current->name))
                return fail(ErrorCode::UnsafePath, "unsafe APFS path component");
            components.push_back(current->name);
            if (current->parent == kApfsRootDirectoryId || current->parent == kApfsRootParentId)
                break;
            const auto parent = directoryByChild.find(current->parent);
            if (parent == directoryByChild.end())
                return fail(ErrorCode::Corrupt, "APFS directory parent chain is broken");
            current = parent->second;
            if (dep + 1 == opt.maxPathDepth)
                return fail(ErrorCode::LimitExceeded, "APFS path depth cap exceeded");
        }
        p = dest;
        for (auto it = components.rbegin(); it != components.rend(); ++it)
            p /= *it;
        return Status::ok();
    };
    for (const auto& d : dirs) {
        if (d.child == kApfsRootDirectoryId || d.name.empty() || isPrivateNamespace(d))
            continue;
        std::filesystem::path p;
        st = pathFor(d, p);
        if (!st)
            return st;
        const auto ii = inodes.find(d.child);
        const std::uint16_t mode = ii == inodes.end() ? 0 : ii->second.mode;
        const bool isDir = (d.flags & 0x0f) == 4 || (mode & 0170000u) == 0040000u;
        if (isDir) {
            st = output.ensureDirectory(p);
            if (!st)
                return st;
            ++rep.directories;
            continue;
        }
        if ((mode & 0170000u) == 0120000u) {
            rep.warnings.push_back(
                "APFS symlink xattr extraction is not yet implemented; skipped: " +
                p.filename().string());
            continue;
        }
        if (ii == inodes.end())
            continue;
        auto ex = extents.find(ii->second.privateId);
        if (ex == extents.end() && ii->second.size != 0)
            return fail(ErrorCode::Corrupt, "APFS file has no data extents");
        std::vector<std::pair<std::uint64_t, std::uint64_t>> ranges;
        if (ex != extents.end()) {
            auto vec = ex->second;
            std::sort(vec.begin(), vec.end(),
                      [](auto& a, auto& b) { return a.logical < b.logical; });
            std::uint64_t expected = 0;
            for (auto& x : vec) {
                if (x.logical != expected)
                    return fail(ErrorCode::Unsupported,
                                "sparse APFS files are not supported by this extractor");
                std::uint64_t o = 0;
                if (!checkedMul(x.paddr, bs, o) || o > src.size() || x.length > src.size() - o)
                    return fail(ErrorCode::Bounds, "APFS file extent invalid");
                ranges.push_back({o, x.length});
                if (!checkedAdd(expected, x.length, expected))
                    return fail(ErrorCode::Bounds, "APFS extent logical range overflow");
            }
        }
        st = writeFile(output, p, src, ranges, ii->second.size, totalBytes, opt, rep);
        if (!st)
            return st;
    }
    if (opt.progress)
        opt.progress(totalBytes, totalBytes);
    return Status::ok();
}
