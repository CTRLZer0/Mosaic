/*
 * Mosaic — Apple disk image unpacker smoke tests
 * Copyright (C) 2026 seregonwar and Mosaic contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Changelog:
 *   2026-08-27: Initial parser safety and HFS+ extraction smoke suite.
 *   2026-08-27: Verify byte-progress callbacks during extraction.
 *   2026-12-16: Verify escaping HFS+ symlinks are skipped without aborting extraction.
 */
#include <mosaic/vfs/applefs/AppleDiskUnpacker.h>

#include <bzlib.h>

#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string_view>
#include <vector>

using namespace mosaic::vfs::applefs;

static void be16(std::vector<std::byte>& b, std::size_t o, std::uint16_t v) {
    b[o] = std::byte(v >> 8);
    b[o + 1] = std::byte(v);
}
static void be32(std::vector<std::byte>& b, std::size_t o, std::uint32_t v) {
    for (int i = 0; i < 4; ++i)
        b[o + i] = std::byte(v >> (24 - i * 8));
}
static void be64(std::vector<std::byte>& b, std::size_t o, std::uint64_t v) {
    for (int i = 0; i < 8; ++i)
        b[o + i] = std::byte(v >> (56 - i * 8));
}

static void le16(std::vector<std::byte>& b, std::size_t o, std::uint16_t v) {
    b[o] = std::byte(v);
    b[o + 1] = std::byte(v >> 8);
}
static void le32(std::vector<std::byte>& b, std::size_t o, std::uint32_t v) {
    for (int i = 0; i < 4; ++i)
        b[o + i] = std::byte(v >> (i * 8));
}
static void le64(std::vector<std::byte>& b, std::size_t o, std::uint64_t v) {
    for (int i = 0; i < 8; ++i)
        b[o + i] = std::byte(v >> (i * 8));
}
static void write(const std::filesystem::path& p, const std::vector<std::byte>& b) {
    std::ofstream f(p, std::ios::binary);
    f.write(reinterpret_cast<const char*>(b.data()), b.size());
}

static std::string base64(const std::vector<std::byte>& bytes) {
    static constexpr char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string result;
    result.reserve((bytes.size() + 2) / 3 * 4);
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        const auto remaining = bytes.size() - i;
        const auto a = std::to_integer<unsigned char>(bytes[i]);
        const auto b = remaining > 1 ? std::to_integer<unsigned char>(bytes[i + 1]) : 0;
        const auto c = remaining > 2 ? std::to_integer<unsigned char>(bytes[i + 2]) : 0;
        result.push_back(alphabet[a >> 2]);
        result.push_back(alphabet[((a & 3u) << 4) | (b >> 4)]);
        result.push_back(remaining > 1 ? alphabet[((b & 15u) << 2) | (c >> 6)] : '=');
        result.push_back(remaining > 2 ? alphabet[c & 63u] : '=');
    }
    return result;
}

// Minimal but structurally real HFS+ image: volume header, catalog header node,
// one leaf node with one regular file, and the file's primary data extent.
static std::vector<std::byte> hfsFixture() {
    constexpr std::uint32_t bs = 4096;
    std::vector<std::byte> b(bs * 8);
    be16(b, 1024, 0x482b);
    be32(b, 1024 + 40, bs); // signature + block size
    // catalog fork @ block 1, two blocks
    be64(b, 1024 + 272, bs * 2);
    be32(b, 1024 + 272 + 12, 2);
    be32(b, 1024 + 272 + 16, 1);
    be32(b, 1024 + 272 + 20, 2);
    const std::size_t h = bs;
    b[h + 8] = std::byte{1};
    be16(b, h + 10, 3); // header node, 3 records
    be16(b, h + 14 + 18, bs);
    be32(b, h + 14 + 22, 2); // node size, total nodes
    // Header record offsets at end; enough for parser.
    be16(b, h + bs - 2, 14);
    be16(b, h + bs - 4, 120);
    be16(b, h + bs - 6, 248);
    be16(b, h + bs - 8, 504);
    const std::size_t n = bs * 2;
    b[n + 8] = std::byte{0xff};
    be16(b, n + 10, 1); // leaf, one record
    const std::size_t r = n + 14;
    be16(b, r, 6 + 2 * 9);
    be32(b, r + 2, 2);
    be16(b, r + 6, 9);
    const char* name = "hello.txt";
    for (int i = 0; i < 9; ++i)
        be16(b, r + 8 + i * 2, name[i]);
    std::size_t d = r + 2 + (6 + 18);
    if (d & 1)
        ++d;
    be16(b, d, 2);
    be32(b, d + 8, 16);
    be16(b, d + 42, 0100644);
    be64(b, d + 88, 5);
    be32(b, d + 88 + 12, 1);
    be32(b, d + 88 + 16, 4);
    be32(b, d + 88 + 20, 1);
    be16(b, n + bs - 2, 14);
    be16(b, n + bs - 4, static_cast<std::uint16_t>(d + 248 - n));
    std::memcpy(b.data() + bs * 4, "hello", 5);
    return b;
}

static std::vector<std::byte> hfsSymlinkFixture(std::string_view name,
                                                std::string_view target) {
    constexpr std::uint32_t bs = 4096;
    auto b = hfsFixture();
    const std::size_t n = bs * 2;
    be16(b, n + 10, 2);
    const std::size_t r = n + 400;
    be16(b, r, static_cast<std::uint16_t>(6 + 2 * name.size()));
    be32(b, r + 2, 2);
    be16(b, r + 6, static_cast<std::uint16_t>(name.size()));
    for (std::size_t i = 0; i < name.size(); ++i)
        be16(b, r + 8 + i * 2, static_cast<unsigned char>(name[i]));
    std::size_t d = r + 2 + 6 + 2 * name.size();
    if (d & 1)
        ++d;
    be16(b, d, 2);
    be32(b, d + 8, 17);
    be16(b, d + 42, 0120777);
    be64(b, d + 88, target.size());
    be32(b, d + 88 + 12, 1);
    be32(b, d + 88 + 16, 3);
    be32(b, d + 88 + 20, 1);
    be16(b, n + bs - 4, static_cast<std::uint16_t>(r - n));
    std::memcpy(b.data() + bs * 3, target.data(), target.size());
    return b;
}

// Small APFS fixture covering the full reader path: container NXSB, container
// object map, APSB volume, volume object map, fs-tree leaf, inode/drec/extent.
static std::vector<std::byte> apfsFixture() {
    constexpr std::uint32_t bs = 4096;
    std::vector<std::byte> b(bs * 8, std::byte{0});
    auto block = [&](std::size_t n) { return n * static_cast<std::size_t>(bs); };

    // Container superblock (physical block 0).
    le64(b, 16, 1);
    le32(b, 32, 0x4253584e);
    le32(b, 36, bs);
    le64(b, 160, 1);
    le32(b, 180, 1);
    le64(b, 184, 100);

    // Container OMAP object (block 1) -> fixed-kv tree at block 2.
    le64(b, block(1) + 48, 2);
    const auto omapTree = block(2);
    le16(b, omapTree + 32, 0x0007);
    le32(b, omapTree + 36, 1);
    le16(b, omapTree + 40, 0);
    le16(b, omapTree + 42, 4);
    const auto omapFoot = omapTree + bs - 40;
    le32(b, omapFoot + 8, 16);
    le32(b, omapFoot + 12, 16);
    le16(b, omapTree + 56, 0);
    le16(b, omapTree + 58, 16); // key offset, reversed value offset
    le64(b, omapTree + 60, 100);
    le64(b, omapTree + 68, 1);
    const auto ov = omapTree + bs - 40 - 16;
    le32(b, ov, 0);
    le64(b, ov + 8, 3);

    // Volume superblock (block 3), with a volume OMAP at block 4 and fs tree OID 300.
    le64(b, block(3) + 16, 1);
    le32(b, block(3) + 32, 0x42535041);
    le64(b, block(3) + 128, 4);
    le64(b, block(3) + 136, 300);
    le64(b, block(3) + 256, 0);
    le64(b, block(4) + 48, 5);

    // Volume OMAP (block 5) maps fs-tree object 300 -> physical block 6.
    const auto vomap = block(5);
    le16(b, vomap + 32, 0x0007);
    le32(b, vomap + 36, 1);
    le16(b, vomap + 40, 0);
    le16(b, vomap + 42, 4);
    const auto vfoot = vomap + bs - 40;
    le32(b, vfoot + 8, 16);
    le32(b, vfoot + 12, 16);
    le16(b, vomap + 56, 0);
    le16(b, vomap + 58, 16);
    le64(b, vomap + 60, 300);
    le64(b, vomap + 68, 1);
    const auto vv = vomap + bs - 40 - 16;
    le32(b, vv, 0);
    le64(b, vv + 8, 6);

    // Variable-kv root/leaf fs-tree with inode, directory record and file extent.
    const auto tree = block(6);
    le16(b, tree + 32, 0x0003);
    le32(b, tree + 36, 4);
    le16(b, tree + 40, 0);
    le16(b, tree + 42, 32);
    const auto keyBase = tree + 88;
    const auto valBase = tree + bs - 40;
    // inode key/value for inode 10, private id 11, regular mode, logical size 5.
    le16(b, tree + 56, 0);
    le16(b, tree + 58, 8);
    le16(b, tree + 60, 108);
    le16(b, tree + 62, 108);
    le64(b, keyBase, (3ull << 60) | 10ull);
    auto inode = valBase - 108;
    le64(b, inode, 2);
    le64(b, inode + 8, 11);
    le16(b, inode + 80, 0100644);
    le16(b, inode + 92, 1);
    le16(b, inode + 94, 8);
    b[inode + 96] = std::byte{8};
    le16(b, inode + 98, 8);
    le64(b, inode + 100, 5);
    // directory record: parent 2 -> child inode 10, name hello.txt.
    constexpr char name[] = "hello.txt";
    constexpr std::uint32_t nameBytes = sizeof(name);
    le16(b, tree + 64, 8);
    le16(b, tree + 66, 12 + nameBytes);
    le16(b, tree + 68, 126);
    le16(b, tree + 70, 18);
    le64(b, keyBase + 8, (9ull << 60) | 2ull);
    le32(b, keyBase + 16, nameBytes);
    std::memcpy(b.data() + keyBase + 20, name, nameBytes);
    auto drec = valBase - 126;
    le64(b, drec, 10);
    le16(b, drec + 16, 8);
    // file extent: private id 11, logical offset 0 -> physical block 7, length 5.
    const auto extentKey = 8 + 12 + nameBytes;
    le16(b, tree + 72, extentKey);
    le16(b, tree + 74, 16);
    le16(b, tree + 76, 150);
    le16(b, tree + 78, 24);
    le64(b, keyBase + extentKey, (8ull << 60) | 11ull);
    le64(b, keyBase + extentKey + 8, 0);
    auto extent = valBase - 150;
    le64(b, extent, 5);
    le64(b, extent + 8, 7);
    // APFS also stores a private metadata namespace below parent sentinel 1.
    // It must not make an otherwise valid directory chain appear corrupted.
    constexpr char privateName[] = "private-dir";
    constexpr std::uint32_t privateNameBytes = sizeof(privateName);
    const auto privateKeyOffset = extentKey + 16;
    le16(b, tree + 80, privateKeyOffset);
    le16(b, tree + 82, 12 + privateNameBytes);
    le16(b, tree + 84, 168);
    le16(b, tree + 86, 18);
    le64(b, keyBase + privateKeyOffset, (9ull << 60) | 1ull);
    le32(b, keyBase + privateKeyOffset + 8, privateNameBytes);
    std::memcpy(b.data() + keyBase + privateKeyOffset + 12, privateName, privateNameBytes);
    auto privateValue = valBase - 168;
    le64(b, privateValue, 3);
    le16(b, privateValue + 16, 4);
    std::memcpy(b.data() + block(7), "hello", 5);
    return b;
}

static std::vector<std::byte> udifZlibFixture() {
    static constexpr unsigned char compressed[] = {
        0x78, 0xda, 0xed, 0xd9, 0xbd, 0x0a, 0xc2, 0x30, 0x10, 0x00, 0xe0, 0xf3, 0x6f, 0x70, 0x11,
        0x47, 0xc7, 0xee, 0x82, 0xcf, 0xe1, 0x8b, 0x14, 0x3a, 0x14, 0xba, 0x74, 0x70, 0xf5, 0x5d,
        0x7c, 0xc8, 0x6e, 0x1a, 0xb4, 0x41, 0x27, 0x15, 0x11, 0xc4, 0xf6, 0xfb, 0x42, 0x48, 0x02,
        0x19, 0x8e, 0x9b, 0xee, 0x92, 0x08, 0x60, 0xac, 0xf6, 0xdb, 0x77, 0x6f, 0xae, 0x47, 0x94,
        0x95, 0x22, 0x6f, 0xa6, 0x69, 0x4e, 0xfa, 0x15, 0x00, 0x00, 0x06, 0x23, 0x15, 0xb9, 0xb3,
        0x27, 0x55, 0xbf, 0xfa, 0x17, 0x00, 0x00, 0x00, 0xfe, 0xb1, 0xdf, 0xef, 0xa2, 0x8b, 0x43,
        0xac, 0xf2, 0xf9, 0x7c, 0xfb, 0xe7, 0xda, 0x5c, 0x7b, 0xfd, 0x65, 0x54, 0x51, 0x46, 0x9d,
        0x46, 0x13, 0xbb, 0x68, 0xd3, 0xbd, 0xf6, 0xe1, 0x05, 0xe0, 0xc5, 0x47, 0xe0, 0xf1, 0xf4,
        0x41, 0x38, 0x8b, 0x1c, 0x56, 0x9a, 0xf3, 0x7e, 0x05, 0x00, 0x00, 0x00, 0xbe, 0xf1, 0x06,
        0x50, 0xdc, 0xfb, 0x7f, 0x00, 0x00, 0x00, 0x60, 0xb8, 0xaa, 0xb2, 0xae, 0x1b, 0x69, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80,
        0x9f, 0xba, 0x00, 0xa5, 0xde, 0x0b, 0x80};
    constexpr const char* mish =
        "bWlzaAAAAAEAAAAAAAAAAAAAAAAAAABAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
        "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
        "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
        "ABgAAABQAAAAAAAAAAAAAAAAAAAAAAAABAAAAAAAAAAAAAAAAAAAAArA==";
    const std::string xml =
        std::string("<?xml version=\"1.0\"?><plist><dict><key>blkx</key><array><dict><data>") +
        mish + "</data></dict></array></dict></plist>";
    std::vector<std::byte> out(sizeof(compressed) + xml.size() + 512, std::byte{0});
    std::memcpy(out.data(), compressed, sizeof(compressed));
    std::memcpy(out.data() + sizeof(compressed), xml.data(), xml.size());
    const std::size_t t = out.size() - 512;
    be32(out, t, 0x6b6f6c79);
    be32(out, t + 4, 4);
    be32(out, t + 8, 512);
    be64(out, t + 24, 0);
    be64(out, t + 32, sizeof(compressed));
    be64(out, t + 216, sizeof(compressed));
    be64(out, t + 224, xml.size());
    be64(out, t + 492, 64);
    return out;
}

static std::vector<std::byte> udifBzip2Fixture() {
    const auto payload = hfsFixture();
    std::vector<char> compressed(payload.size() + payload.size() / 100 + 700);
    unsigned int compressedLength = static_cast<unsigned int>(compressed.size());
    std::vector<char> source(payload.size());
    std::memcpy(source.data(), payload.data(), payload.size());
    const int result = BZ2_bzBuffToBuffCompress(compressed.data(), &compressedLength, source.data(),
                                                static_cast<unsigned int>(source.size()), 9, 0, 30);
    assert(result == BZ_OK);

    std::vector<std::byte> mish(244, std::byte{0});
    be32(mish, 0, 0x6d697368);
    be64(mish, 8, 0);
    be64(mish, 24, 0);
    be32(mish, 200, 1);
    be32(mish, 204, 0x80000006u);
    be64(mish, 212, 0);
    be64(mish, 220, 64);
    be64(mish, 228, 0);
    be64(mish, 236, compressedLength);
    const std::string xml =
        std::string("<?xml version=\"1.0\"?><plist><dict><key>blkx</key><array><dict><data>") +
        base64(mish) + "</data></dict></array></dict></plist>";
    std::vector<std::byte> image(compressedLength + xml.size() + 512, std::byte{0});
    std::memcpy(image.data(), compressed.data(), compressedLength);
    std::memcpy(image.data() + compressedLength, xml.data(), xml.size());
    const std::size_t trailer = image.size() - 512;
    be32(image, trailer, 0x6b6f6c79);
    be32(image, trailer + 4, 4);
    be32(image, trailer + 8, 512);
    be64(image, trailer + 24, 0);
    be64(image, trailer + 216, compressedLength);
    be64(image, trailer + 224, xml.size());
    be64(image, trailer + 492, 64);
    return image;
}

int main() {
    const auto root = std::filesystem::temp_directory_path() / "mosaic-applefs-smoke";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root);
    auto good = root / "hfs.img";
    write(good, hfsFixture());
    FileSystemKind k{};
    bool u = true;
    auto st = AppleDiskUnpacker::inspect(good, k, u);
    assert(st);
    assert(k == FileSystemKind::HFSPlus && !u);
    UnpackReport rep;
    st = AppleDiskUnpacker::unpack(good, root / "out", {}, &rep);
    assert(st);
    assert(rep.files == 1);
    std::ifstream f(root / "out" / "hello.txt", std::ios::binary);
    std::string s(5, '\0');
    f.read(s.data(), 5);
    assert(s == "hello");
    std::vector<std::uint64_t> progressBytes;
    std::vector<std::uint64_t> progressTotals;
    UnpackOptions tracked;
    tracked.progress = [&](std::uint64_t done, std::uint64_t total) {
        progressBytes.push_back(done);
        progressTotals.push_back(total);
    };
    UnpackReport trackedReport;
    st = AppleDiskUnpacker::unpack(good, root / "progressout", tracked, &trackedReport);
    assert(st && trackedReport.files == 1 && !progressBytes.empty() && progressBytes.front() == 0 &&
           progressBytes.back() == 5 && progressTotals.back() == 5);
    auto dmg = root / "zlib.dmg";
    write(dmg, udifZlibFixture());
    u = false;
    st = AppleDiskUnpacker::inspect(dmg, k, u);
    assert(st && u && k == FileSystemKind::HFSPlus);
    UnpackReport dr;
    st = AppleDiskUnpacker::unpack(dmg, root / "dmgout", {}, &dr);
    assert(st && dr.sourceWasUDIF && dr.files == 1);
    std::ifstream df(root / "dmgout" / "hello.txt", std::ios::binary);
    std::string ds(5, '\0');
    df.read(ds.data(), 5);
    assert(ds == "hello");
    auto bzip = root / "bzip2.dmg";
    write(bzip, udifBzip2Fixture());
    u = false;
    st = AppleDiskUnpacker::inspect(bzip, k, u);
    assert(st && u && k == FileSystemKind::HFSPlus);
    UnpackReport br;
    st = AppleDiskUnpacker::unpack(bzip, root / "bzipout", {}, &br);
    assert(st && br.sourceWasUDIF && br.files == 1);
    std::ifstream bf(root / "bzipout" / "hello.txt", std::ios::binary);
    std::string bs(5, '\0');
    bf.read(bs.data(), 5);
    assert(bs == "hello");
    // DMG installers commonly include an Applications -> /Applications link at
    // the volume root. Escaping symlinks are skipped with a warning, not fatal.
    const auto escapingSymlink = root / "hfs-escaping-symlink.img";
    write(escapingSymlink, hfsSymlinkFixture("Applications", "/Applications"));
    UnpackReport symlinkReport;
    st = AppleDiskUnpacker::unpack(escapingSymlink, root / "symlinkout", {}, &symlinkReport);
    assert(st && symlinkReport.files == 1 && symlinkReport.symlinks == 0);
    assert(!symlinkReport.warnings.empty());
    assert(!std::filesystem::exists(root / "symlinkout" / "Applications"));
    std::ifstream sf(root / "symlinkout" / "hello.txt", std::ios::binary);
    std::string ss(5, '\0');
    sf.read(ss.data(), 5);
    assert(ss == "hello");
    const auto relativeSymlink = root / "hfs-relative-symlink.img";
    write(relativeSymlink, hfsSymlinkFixture("hello-link", "hello.txt"));
    UnpackReport relativeReport;
    st = AppleDiskUnpacker::unpack(relativeSymlink, root / "relout", {}, &relativeReport);
    assert(st && relativeReport.files == 1 && relativeReport.symlinks == 1 &&
           relativeReport.warnings.empty());
    assert(std::filesystem::is_symlink(
        std::filesystem::symlink_status(root / "relout" / "hello-link")));
    // Extraction must never follow a caller-controlled destination symlink.
    const auto escapeRoot = root / "escape-root";
    std::filesystem::create_directories(escapeRoot);
    const auto linkedOutput = root / "linked-output";
    std::filesystem::create_directory_symlink(escapeRoot, linkedOutput, ec);
    assert(!ec);
    UnpackReport linkedReport;
    st = AppleDiskUnpacker::unpack(good, linkedOutput, {}, &linkedReport);
    assert(!st && !std::filesystem::exists(escapeRoot / "hello.txt"));
    std::filesystem::remove(linkedOutput, ec);

    auto ap = root / "apfs.img";
    write(ap, apfsFixture());
    u = true;
    st = AppleDiskUnpacker::inspect(ap, k, u);
    assert(st && !u && k == FileSystemKind::APFS);
    UnpackReport ar;
    st = AppleDiskUnpacker::unpack(ap, root / "apfsout", {}, &ar);
    assert(st && ar.files == 1 && ar.directories == 0 &&
           !std::filesystem::exists(root / "apfsout" / "private-dir"));
    std::ifstream af(root / "apfsout" / "hello.txt", std::ios::binary);
    std::string as(5, '\0');
    af.read(as.data(), 5);
    assert(as == "hello");

    // A file may have more than one directory record (hard-link style aliasing).
    // The path of one record must never be rewritten by a later record for the same inode.
    auto aliasedApfs = apfsFixture();
    constexpr std::size_t apfsBlockSize = 4096;
    constexpr std::size_t fsTree = 6 * apfsBlockSize;
    constexpr std::size_t fsValueBase = fsTree + apfsBlockSize - 40;
    constexpr std::size_t privateDirectoryValue = fsValueBase - 168;
    le64(aliasedApfs, privateDirectoryValue, 10);
    const auto aliasedImage = root / "apfs-alias.img";
    write(aliasedImage, aliasedApfs);
    UnpackReport aliasReport;
    st = AppleDiskUnpacker::unpack(aliasedImage, root / "apfs-alias-out", {}, &aliasReport);
    assert(st && aliasReport.files == 1);
    assert(std::filesystem::exists(root / "apfs-alias-out" / "hello.txt"));
    assert(!std::filesystem::exists(root / "apfs-alias-out" / "private-dir"));
    // Truncation and bogus APFS/NXSB block-size cases must fail without touching memory out of
    // bounds.
    write(root / "tiny.img", std::vector<std::byte>(17));
    st = AppleDiskUnpacker::inspect(root / "tiny.img", k, u);
    assert(!st);
    std::vector<std::byte> apfs(4096);
    apfs[32] = std::byte{'N'};
    apfs[33] = std::byte{'X'};
    apfs[34] = std::byte{'S'};
    apfs[35] = std::byte{'B'};
    apfs[36] = std::byte{1};
    write(root / "bad-apfs.img", apfs);
    st = AppleDiskUnpacker::unpack(root / "bad-apfs.img", root / "badout");
    assert(!st);
    // Path traversal is rejected before materializing the file.
    auto hostile = hfsFixture();
    hostile[2 * 4096 + 14 + 9] = std::byte{'/'};
    write(root / "hostile.img", hostile);
    st = AppleDiskUnpacker::unpack(root / "hostile.img", root / "hostileout");
    assert(!st && st.code == ErrorCode::UnsafePath);
    // UDIF sector multiplication overflow must be rejected before any allocation.
    std::vector<std::byte> overflow(512);
    be32(overflow, 0, 0x6b6f6c79);
    be64(overflow, 492, ~std::uint64_t{0});
    write(root / "overflow.dmg", overflow);
    st = AppleDiskUnpacker::inspect(root / "overflow.dmg", k, u);
    assert(!st && st.code == ErrorCode::Bounds);
    // Mutation/truncation smoke: malformed images may fail in many ways, but none
    // is allowed to over-read, underflow an offset, or crash under sanitizers.
    const auto seed = hfsFixture();
    for (std::size_t i = 1; i <= 32; ++i) {
        auto m = seed;
        const std::size_t pos = (i * 997u) % m.size();
        m[pos] ^= std::byte{static_cast<unsigned char>(i)};
        if (i % 3 == 0)
            m.resize((i * 613u) % m.size() + 1);
        const auto mp = root / ("mut-" + std::to_string(i) + ".img");
        write(mp, m);
        FileSystemKind mk{};
        bool mu = false;
        (void)AppleDiskUnpacker::inspect(mp, mk, mu);
        UnpackOptions mo;
        mo.maxOutputBytes = 1024 * 1024;
        mo.maxFileBytes = 1024 * 1024;
        (void)AppleDiskUnpacker::unpack(mp, root / ("mutout-" + std::to_string(i)), mo);
    }
    // A hostile output cap must stop extraction before writing the file body.
    UnpackOptions capped;
    capped.maxOutputBytes = 4;
    capped.maxFileBytes = 4;
    st = AppleDiskUnpacker::unpack(good, root / "capout", capped);
    assert(!st && st.code == ErrorCode::LimitExceeded);
    std::filesystem::remove_all(root, ec);
    std::cout << "apple_disk_unpacker smoke: ok\n";
}
