/*
 * Mosaic — Android APK asset-manager contracts.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: verifies bounded assets/ reads and guest-facing libandroid.so AAsset
 *         symbols through the semantic resolver rather than direct helpers.
 * Changelog:
 * - 2026-09-01: prove prepared managers open cached members without rescanning EOCD.
 * - 2026-09-01: make directory-name assertions null-safe on regressions.
 * - 2026-09-01: cover indexed AAssetDir root/nested enumeration and rewind.
 */
#include <mosaic/android/AndroidAssetABI.h>
#include <mosaic/android/ApkPackage.h>

#include <zlib.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "TestSupport.h"

namespace {

void append16(std::vector<uint8_t>& out, uint16_t value) {
    out.push_back(static_cast<uint8_t>(value));
    out.push_back(static_cast<uint8_t>(value >> 8u));
}

void append32(std::vector<uint8_t>& out, uint32_t value) {
    out.push_back(static_cast<uint8_t>(value));
    out.push_back(static_cast<uint8_t>(value >> 8u));
    out.push_back(static_cast<uint8_t>(value >> 16u));
    out.push_back(static_cast<uint8_t>(value >> 24u));
}

uint32_t crcOf(const std::vector<uint8_t>& bytes) {
    return static_cast<uint32_t>(crc32(
        crc32(0L, Z_NULL, 0),
        bytes.empty() ? Z_NULL : reinterpret_cast<const Bytef*>(bytes.data()),
        static_cast<uInt>(bytes.size())));
}

struct Entry {
    std::string name;
    std::vector<uint8_t> payload;
    uint32_t localOffset = 0;
    uint32_t crc = 0;
};

std::vector<uint8_t> makeArchive(std::vector<Entry> entries) {
    std::vector<uint8_t> bytes;
    for (auto& entry : entries) {
        entry.localOffset = static_cast<uint32_t>(bytes.size());
        entry.crc = crcOf(entry.payload);
        append32(bytes, 0x04034b50u);
        append16(bytes, 20);
        append16(bytes, 0);
        append16(bytes, 0);  // stored
        append16(bytes, 0);
        append16(bytes, 0);
        append32(bytes, entry.crc);
        append32(bytes, static_cast<uint32_t>(entry.payload.size()));
        append32(bytes, static_cast<uint32_t>(entry.payload.size()));
        append16(bytes, static_cast<uint16_t>(entry.name.size()));
        append16(bytes, 0);
        bytes.insert(bytes.end(), entry.name.begin(), entry.name.end());
        bytes.insert(bytes.end(), entry.payload.begin(), entry.payload.end());
    }

    const uint32_t centralOffset = static_cast<uint32_t>(bytes.size());
    for (const auto& entry : entries) {
        append32(bytes, 0x02014b50u);
        append16(bytes, 20);
        append16(bytes, 20);
        append16(bytes, 0);
        append16(bytes, 0);
        append16(bytes, 0);
        append16(bytes, 0);
        append32(bytes, entry.crc);
        append32(bytes, static_cast<uint32_t>(entry.payload.size()));
        append32(bytes, static_cast<uint32_t>(entry.payload.size()));
        append16(bytes, static_cast<uint16_t>(entry.name.size()));
        append16(bytes, 0);
        append16(bytes, 0);
        append16(bytes, 0);
        append16(bytes, 0);
        append32(bytes, 0);
        append32(bytes, entry.localOffset);
        bytes.insert(bytes.end(), entry.name.begin(), entry.name.end());
    }
    const uint32_t centralSize = static_cast<uint32_t>(bytes.size()) - centralOffset;

    append32(bytes, 0x06054b50u);
    append16(bytes, 0);
    append16(bytes, 0);
    append16(bytes, static_cast<uint16_t>(entries.size()));
    append16(bytes, static_cast<uint16_t>(entries.size()));
    append32(bytes, centralSize);
    append32(bytes, centralOffset);
    append16(bytes, 0);
    return bytes;
}

void writeBytes(const std::filesystem::path& path, const std::vector<uint8_t>& bytes) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
}

std::filesystem::path writeTemp(const std::vector<uint8_t>& bytes) {
    const auto path = std::filesystem::temp_directory_path() /
        "mosaic-android-asset-manager.apk";
    writeBytes(path, bytes);
    return path;
}

void corruptEocdSignature(const std::filesystem::path& path, size_t archiveSize) {
    require(archiveSize >= 22, "test archive has an EOCD record");
    std::fstream file(path, std::ios::binary | std::ios::in | std::ios::out);
    require(file.is_open(), "test can reopen APK for controlled EOCD corruption");
    file.seekp(static_cast<std::streamoff>(archiveSize - 22));
    const char zero = 0;
    file.write(&zero, 1);
    file.flush();
}

template <typename Function>
Function resolved(std::string_view symbol) {
    void* address = mosaic::android::resolveAndroidAssetSymbol(symbol);
    Function function = nullptr;
    static_assert(sizeof(function) == sizeof(address));
    std::memcpy(&function, &address, sizeof(function));
    return function;
}

bool equalsName(const char* value, std::string_view expected) {
    return value != nullptr && std::string_view(value) == expected;
}

}  // namespace

int main() {
    using namespace mosaic::android;

    const std::vector<uint8_t> payload = {'h','e','l','l','o',' ','m','o','s','a','i','c'};
    const auto archive = makeArchive({
        {"AndroidManifest.xml", {}, 0, 0},
        {"assets/data/greeting.txt", payload, 0, 0},
        {"assets/data/other.bin", {'o'}, 0, 0},
        {"assets/data/nested/deep.bin", {'d'}, 0, 0},
        {"assets/empty.bin", {}, 0, 0},
        {"assets/root.txt", {'r'}, 0, 0},
        {"res/raw/not-an-asset.bin", {'x'}, 0, 0},
    });
    const auto apk = writeTemp(archive);

    AndroidAssetManagerHandle* manager = nullptr;
    require(static_cast<bool>(createAndroidAssetManagerHandle(apk, {}, manager)) && manager != nullptr,
            "asset manager attaches to one validated APK container");

    // After preparation, destroy the ZIP directory lookup path while leaving all
    // local headers/payloads intact. Cached descriptors must remain sufficient.
    corruptEocdSignature(apk, archive.size());
    ApkPackageInfo noLongerInspectable;
    require(!inspectApk(apk, noLongerInspectable),
            "controlled EOCD corruption makes a new package inspection fail");

    using Open = void* (*)(AndroidAssetManagerHandle*, const char*, int);
    using OpenDir = void* (*)(AndroidAssetManagerHandle*, const char*);
    using Read = int (*)(void*, void*, size_t);
    using Seek = int64_t (*)(void*, int64_t, int);
    using Length = int64_t (*)(void*);
    using Buffer = const void* (*)(void*);
    using Allocated = int (*)(void*);
    using OpenFd = int (*)(void*, int64_t*, int64_t*);
    using Close = void (*)(void*);
    using DirNext = const char* (*)(void*);
    using DirRewind = void (*)(void*);

    const auto open = resolved<Open>("AAssetManager_open");
    const auto openDir = resolved<OpenDir>("AAssetManager_openDir");
    const auto read = resolved<Read>("AAsset_read");
    const auto seek = resolved<Seek>("AAsset_seek64");
    const auto length = resolved<Length>("AAsset_getLength64");
    const auto remaining = resolved<Length>("AAsset_getRemainingLength64");
    const auto buffer = resolved<Buffer>("AAsset_getBuffer");
    const auto allocated = resolved<Allocated>("AAsset_isAllocated");
    const auto openFd = resolved<OpenFd>("AAsset_openFileDescriptor64");
    const auto close = resolved<Close>("AAsset_close");
    const auto dirNext = resolved<DirNext>("AAssetDir_getNextFileName");
    const auto dirRewind = resolved<DirRewind>("AAssetDir_rewind");
    const auto dirClose = resolved<Close>("AAssetDir_close");
    require(open && openDir && read && seek && length && remaining && buffer && allocated &&
                openFd && close && dirNext && dirRewind && dirClose,
            "supported libandroid AAsset/AAssetDir symbols resolve to guest-callable entry points");

    void* first = open(manager, "data/greeting.txt", 2);
    void* second = open(manager, "data/greeting.txt", 1);
    require(first != nullptr && second != nullptr,
            "cached asset descriptors open members even after EOCD becomes unavailable");
    require(length(first) == static_cast<int64_t>(payload.size()) &&
                remaining(first) == static_cast<int64_t>(payload.size()) &&
                allocated(first) == 1,
            "asset length/allocation metadata reflects the bounded materialized member");
    require(buffer(first) != nullptr &&
                std::memcmp(buffer(first), payload.data(), payload.size()) == 0,
            "AAsset_getBuffer exposes immutable asset bytes without a host path");

    std::array<uint8_t, 5> prefix{};
    require(read(first, prefix.data(), prefix.size()) == 5 &&
                std::memcmp(prefix.data(), payload.data(), prefix.size()) == 0 &&
                remaining(first) == static_cast<int64_t>(payload.size() - prefix.size()),
            "AAsset_read advances only the selected handle cursor");
    require(remaining(second) == static_cast<int64_t>(payload.size()),
            "a second AAsset handle keeps an independent cursor");

    require(seek(first, -3, SEEK_END) == static_cast<int64_t>(payload.size() - 3),
            "AAsset_seek64 supports bounded SEEK_END positioning");
    std::array<uint8_t, 3> suffix{};
    require(read(first, suffix.data(), suffix.size()) == 3 &&
                suffix == std::array<uint8_t, 3>{'a','i','c'} &&
                read(first, suffix.data(), suffix.size()) == 0,
            "asset reads reach EOF without overrunning the member");
    require(seek(first, 1, SEEK_END) == -1 && seek(first, -1, SEEK_SET) == -1,
            "asset seek rejects offsets outside [0,length]");

    int64_t start = 7;
    int64_t fdLength = 9;
    require(openFd(first, &start, &fdLength) == -1,
            "memory-backed APK assets do not leak a host file descriptor");

    void* empty = open(manager, "empty.bin", 3);
    require(empty != nullptr && length(empty) == 0 && remaining(empty) == 0 &&
                buffer(empty) == nullptr,
            "zero-length cached APK assets remain valid handles");

    void* rootDirectory = openDir(manager, "");
    require(rootDirectory != nullptr,
            "AAssetManager_openDir accepts the assets root from the cached index");
    const char* rootFirst = dirNext(rootDirectory);
    const char* rootSecond = dirNext(rootDirectory);
    require(equalsName(rootFirst, "empty.bin") && equalsName(rootSecond, "root.txt") &&
                dirNext(rootDirectory) == nullptr,
            "root AAssetDir enumerates only immediate files in deterministic order");

    void* dataDirectory = openDir(manager, "data");
    require(dataDirectory != nullptr,
            "nested AAssetDir opens a validated relative directory");
    const char* dataFirst = dirNext(dataDirectory);
    const char* dataSecond = dirNext(dataDirectory);
    require(equalsName(dataFirst, "greeting.txt") && equalsName(dataSecond, "other.bin") &&
                dirNext(dataDirectory) == nullptr,
            "nested AAssetDir does not flatten deeper descendants");
    dirRewind(dataDirectory);
    const char* rewound = dirNext(dataDirectory);
    require(equalsName(rewound, "greeting.txt"),
            "AAssetDir_rewind restores the snapshot cursor");

    void* deepDirectory = openDir(manager, "data/nested");
    require(deepDirectory != nullptr,
            "deeper AAssetDir opens a validated relative directory");
    const char* deepFirst = dirNext(deepDirectory);
    require(equalsName(deepFirst, "deep.bin") && dirNext(deepDirectory) == nullptr,
            "AAssetDir can enumerate an explicitly opened deeper directory");
    void* missingDirectory = openDir(manager, "does-not-exist");
    require(missingDirectory != nullptr && dirNext(missingDirectory) == nullptr,
            "safe absent directories produce an empty snapshot rather than escaping assets/");

    require(openDir(manager, "../escape") == nullptr &&
                openDir(manager, "/absolute") == nullptr &&
                openDir(manager, "data/") == nullptr &&
                openDir(manager, "assets/data") == nullptr,
            "directory ABI rejects traversal, absolute, noncanonical and double-prefixed paths");

    require(open(manager, "../escape", 0) == nullptr &&
                open(manager, "/absolute", 0) == nullptr &&
                open(manager, "assets/data/greeting.txt", 0) == nullptr &&
                open(manager, "missing.bin", 0) == nullptr &&
                open(manager, "data/greeting.txt", 99) == nullptr,
            "asset ABI fails closed for traversal, absolute, double-prefixed, missing and invalid-mode opens");

    require(isAndroidAssetSymbol("AAsset_read") &&
                isAndroidAssetSymbol("AAssetManager_openDir") &&
                isAndroidAssetSymbol("AAssetDir_getNextFileName") &&
                !isAndroidAssetSymbol("AAssetManager_fromJava") &&
                resolveAndroidAssetSymbol("AAssetManager_fromJava") == nullptr &&
                resolveAndroidAssetSymbol(std::string_view{"AAsset_read\0escape", 18}) == nullptr,
            "asset symbol resolver exposes only the supported fail-closed ABI surface");

    dirClose(missingDirectory);
    dirClose(deepDirectory);
    dirClose(dataDirectory);
    dirClose(rootDirectory);
    close(empty);
    close(second);
    close(first);
    destroyAndroidAssetManagerHandle(manager);

    // Restore the central directory for a fresh manager creation; this confirms
    // that only prepared managers survive the deliberate post-prepare corruption.
    writeBytes(apk, archive);
    AndroidAssetManagerConfig tiny;
    tiny.maxAssetBytes = 4;
    manager = nullptr;
    require(static_cast<bool>(createAndroidAssetManagerHandle(apk, tiny, manager)) && manager != nullptr,
            "asset manager accepts a smaller per-handle policy cap");
    require(open(manager, "data/greeting.txt", 0) == nullptr,
            "asset open enforces the configured uncompressed-byte ceiling");
    destroyAndroidAssetManagerHandle(manager);

    std::filesystem::remove(apk);
    return 0;
}
