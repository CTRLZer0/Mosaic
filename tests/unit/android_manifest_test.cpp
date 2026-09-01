/*
 * Mosaic — experimental Android binary manifest tests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Synthetic compiled-manifest/APK coverage for metadata extraction,
 *         DEFLATE entry access and normalized ARM64 launch descriptors.
 * Changelog:
 * - 2026-08-31: initial Android binary manifest and launch tests.
 */
#include <mosaic/android/AndroidLaunch.h>
#include <mosaic/android/AndroidManifest.h>
#include <mosaic/android/ApkPackage.h>

#include <zlib.h>

#include <cassert>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

constexpr uint32_t kNoIndex = 0xffffffffu;
constexpr uint8_t kTypeString = 0x03;
constexpr uint8_t kTypeIntDec = 0x10;
constexpr uint8_t kTypeIntBoolean = 0x12;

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

void patch32(std::vector<uint8_t>& out, size_t offset, uint32_t value) {
    out[offset] = static_cast<uint8_t>(value);
    out[offset + 1] = static_cast<uint8_t>(value >> 8u);
    out[offset + 2] = static_cast<uint8_t>(value >> 16u);
    out[offset + 3] = static_cast<uint8_t>(value >> 24u);
}

uint32_t crc(const std::vector<uint8_t>& data) {
    uLong value = crc32(0L, Z_NULL, 0);
    size_t offset = 0;
    while (offset < data.size()) {
        const size_t count = std::min<size_t>(data.size() - offset,
                                              std::numeric_limits<uInt>::max());
        value = crc32(value, reinterpret_cast<const Bytef*>(data.data() + offset),
                      static_cast<uInt>(count));
        offset += count;
    }
    return static_cast<uint32_t>(value);
}

std::vector<uint8_t> rawDeflate(const std::vector<uint8_t>& input) {
    z_stream stream{};
    assert(deflateInit2(&stream, Z_BEST_SPEED, Z_DEFLATED, -MAX_WBITS, 8,
                        Z_DEFAULT_STRATEGY) == Z_OK);
    std::vector<uint8_t> output(compressBound(static_cast<uLong>(input.size())) + 32u);
    stream.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(input.data()));
    stream.avail_in = static_cast<uInt>(input.size());
    stream.next_out = reinterpret_cast<Bytef*>(output.data());
    stream.avail_out = static_cast<uInt>(output.size());
    assert(deflate(&stream, Z_FINISH) == Z_STREAM_END);
    output.resize(stream.total_out);
    deflateEnd(&stream);
    return output;
}

struct XmlAttribute {
    uint32_t name;
    uint32_t raw = kNoIndex;
    uint8_t type = kTypeString;
    uint32_t data = 0;
};

void appendStart(std::vector<uint8_t>& out, uint32_t name,
                 const std::vector<XmlAttribute>& attributes) {
    const uint32_t chunkSize = 16u + 20u + static_cast<uint32_t>(attributes.size()) * 20u;
    append16(out, 0x0102);
    append16(out, 16);
    append32(out, chunkSize);
    append32(out, 0);
    append32(out, kNoIndex);
    append32(out, kNoIndex);
    append32(out, name);
    append16(out, 20);
    append16(out, 20);
    append16(out, static_cast<uint16_t>(attributes.size()));
    append16(out, 0);
    append16(out, 0);
    append16(out, 0);
    for (const auto& attr : attributes) {
        append32(out, kNoIndex);
        append32(out, attr.name);
        append32(out, attr.raw);
        append16(out, 8);
        out.push_back(0);
        out.push_back(attr.type);
        append32(out, attr.data);
    }
}

void appendEnd(std::vector<uint8_t>& out, uint32_t name) {
    append16(out, 0x0103);
    append16(out, 16);
    append32(out, 24);
    append32(out, 0);
    append32(out, kNoIndex);
    append32(out, kNoIndex);
    append32(out, name);
}

std::vector<uint8_t> makeStringPool(const std::vector<std::string>& strings) {
    std::vector<uint8_t> encoded;
    std::vector<uint32_t> offsets;
    for (const auto& string : strings) {
        assert(string.size() < 128);
        offsets.push_back(static_cast<uint32_t>(encoded.size()));
        encoded.push_back(static_cast<uint8_t>(string.size()));
        encoded.push_back(static_cast<uint8_t>(string.size()));
        encoded.insert(encoded.end(), string.begin(), string.end());
        encoded.push_back(0);
    }
    while ((encoded.size() & 3u) != 0) encoded.push_back(0);

    const uint32_t stringsStart = 28u + static_cast<uint32_t>(offsets.size()) * 4u;
    const uint32_t size = stringsStart + static_cast<uint32_t>(encoded.size());
    std::vector<uint8_t> out;
    append16(out, 0x0001);
    append16(out, 28);
    append32(out, size);
    append32(out, static_cast<uint32_t>(strings.size()));
    append32(out, 0);
    append32(out, 0x00000100u);
    append32(out, stringsStart);
    append32(out, 0);
    for (uint32_t offset : offsets) append32(out, offset);
    out.insert(out.end(), encoded.begin(), encoded.end());
    return out;
}

std::vector<uint8_t> makeManifest() {
    const std::vector<std::string> strings{
        "manifest", "package", "com.example.mosaic", "versionCode", "versionName", "1.2.3",
        "uses-sdk", "minSdkVersion", "targetSdkVersion", "application", "name", "activity",
        ".MainActivity", "exported", "intent-filter", "action", "android.intent.action.MAIN",
        "category", "android.intent.category.LAUNCHER"
    };
    enum : uint32_t {
        Manifest, Package, PackageValue, VersionCode, VersionName, VersionNameValue,
        UsesSdk, MinSdk, TargetSdk, Application, Name, Activity, ActivityValue, Exported,
        IntentFilter, Action, MainAction, Category, LauncherCategory
    };

    std::vector<uint8_t> out;
    append16(out, 0x0003);
    append16(out, 8);
    append32(out, 0);
    const auto pool = makeStringPool(strings);
    out.insert(out.end(), pool.begin(), pool.end());

    appendStart(out, Manifest, {
        {Package, PackageValue, kTypeString, PackageValue},
        {VersionCode, kNoIndex, kTypeIntDec, 42},
        {VersionName, VersionNameValue, kTypeString, VersionNameValue},
    });
    appendStart(out, UsesSdk, {
        {MinSdk, kNoIndex, kTypeIntDec, 26},
        {TargetSdk, kNoIndex, kTypeIntDec, 35},
    });
    appendEnd(out, UsesSdk);
    appendStart(out, Application, {});
    appendStart(out, Activity, {
        {Name, ActivityValue, kTypeString, ActivityValue},
        {Exported, kNoIndex, kTypeIntBoolean, 1},
    });
    appendStart(out, IntentFilter, {});
    appendStart(out, Action, {{Name, MainAction, kTypeString, MainAction}});
    appendEnd(out, Action);
    appendStart(out, Category, {{Name, LauncherCategory, kTypeString, LauncherCategory}});
    appendEnd(out, Category);
    appendEnd(out, IntentFilter);
    appendEnd(out, Activity);
    appendEnd(out, Application);
    appendEnd(out, Manifest);
    patch32(out, 4, static_cast<uint32_t>(out.size()));
    return out;
}

struct ZipEntry {
    std::string name;
    std::vector<uint8_t> data;
    bool deflated = false;
};

std::vector<uint8_t> makeApk(const std::vector<ZipEntry>& inputEntries) {
    struct CentralEntry {
        std::string name;
        std::vector<uint8_t> payload;
        uint32_t crc = 0;
        uint32_t uncompressed = 0;
        uint32_t localOffset = 0;
        uint16_t method = 0;
    };

    std::vector<uint8_t> bytes;
    std::vector<CentralEntry> entries;
    for (const auto& input : inputEntries) {
        CentralEntry entry;
        entry.name = input.name;
        entry.uncompressed = static_cast<uint32_t>(input.data.size());
        entry.crc = crc(input.data);
        entry.method = input.deflated ? 8 : 0;
        entry.payload = input.deflated ? rawDeflate(input.data) : input.data;
        entry.localOffset = static_cast<uint32_t>(bytes.size());

        append32(bytes, 0x04034b50u);
        append16(bytes, 20);
        append16(bytes, 0);
        append16(bytes, entry.method);
        append16(bytes, 0);
        append16(bytes, 0);
        append32(bytes, entry.crc);
        append32(bytes, static_cast<uint32_t>(entry.payload.size()));
        append32(bytes, entry.uncompressed);
        append16(bytes, static_cast<uint16_t>(entry.name.size()));
        append16(bytes, 0);
        bytes.insert(bytes.end(), entry.name.begin(), entry.name.end());
        bytes.insert(bytes.end(), entry.payload.begin(), entry.payload.end());
        entries.push_back(std::move(entry));
    }

    const uint32_t centralOffset = static_cast<uint32_t>(bytes.size());
    for (const auto& entry : entries) {
        append32(bytes, 0x02014b50u);
        append16(bytes, 20);
        append16(bytes, 20);
        append16(bytes, 0);
        append16(bytes, entry.method);
        append16(bytes, 0);
        append16(bytes, 0);
        append32(bytes, entry.crc);
        append32(bytes, static_cast<uint32_t>(entry.payload.size()));
        append32(bytes, entry.uncompressed);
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

std::filesystem::path writeTemp(const std::vector<uint8_t>& bytes) {
    const auto path = std::filesystem::temp_directory_path() / "mosaic-android-manifest-test.apk";
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    return path;
}

}  // namespace

int main() {
    using namespace mosaic::android;

    const auto manifest = makeManifest();
    AndroidManifestInfo parsed;
    assert(parseAndroidBinaryManifest(manifest, parsed));
    assert(parsed.packageName == "com.example.mosaic");
    assert(parsed.hasVersionCode && parsed.versionCode == 42);
    assert(parsed.versionName == "1.2.3");
    assert(parsed.hasMinSdk && parsed.minSdk == 26);
    assert(parsed.hasTargetSdk && parsed.targetSdk == 35);
    assert(parsed.launchActivity == ".MainActivity");
    assert(parsed.launchActivityExported);
    assert(resolveAndroidComponentName(parsed.packageName, parsed.launchActivity) ==
           "com.example.mosaic.MainActivity");

    const auto apk = makeApk({
        {"AndroidManifest.xml", manifest, true},
        {"classes.dex", {'d', 'e', 'x', '\n'}, false},
        {"lib/arm64-v8a/libguest.so", {0x7f, 'E', 'L', 'F'}, false},
        {"lib/x86_64/libguest.so", {0x7f, 'E', 'L', 'F'}, false},
    });
    const auto path = writeTemp(apk);

    AndroidManifestInfo fromApk;
    assert(inspectAndroidManifest(path, fromApk));
    assert(fromApk.packageName == parsed.packageName);

    AndroidLaunchDescriptor launch;
    assert(buildAndroidLaunchDescriptor(path, launch));
    assert(launch.packageName == "com.example.mosaic");
    assert(launch.componentName == "com.example.mosaic.MainActivity");
    assert(launch.targetActivity == "com.example.mosaic.MainActivity");
    assert(launch.minSdk == 26);
    assert(launch.targetSdk == 35);
    assert(launch.hasNativeCode);
    assert(launch.nativeAbi == ApkAbi::Arm64V8a);
    assert(launch.dexEntries.size() == 1);
    assert(launch.nativeLibraryEntries.size() == 1);

    std::vector<uint8_t> bounded;
    const auto tooSmall = readApkEntry(path, "AndroidManifest.xml", manifest.size() - 1, bounded);
    assert(!tooSmall);
    assert(tooSmall.code == mosaic::core::StatusCode::Unsupported);

    std::filesystem::remove(path);

    auto invalid = manifest;
    invalid[0] = '<';
    AndroidManifestInfo invalidInfo;
    assert(!parseAndroidBinaryManifest(invalid, invalidInfo));

    return 0;
}
