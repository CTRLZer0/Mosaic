/*
 * Mosaic — experimental Android native linker-plan tests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Synthetic APK/ELF coverage for packaged/platform dependency
 *         resolution, deterministic load order, SCC cycles and missing ABIs.
 * Changelog:
 * - 2026-09-01: initial Android native link-plan contracts.
 */
#include <mosaic/android/AndroidNativeLinker.h>
#include <mosaic/android/ApkPackage.h>

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

void write16(std::vector<uint8_t>& bytes, size_t offset, uint16_t value) {
    bytes[offset] = static_cast<uint8_t>(value);
    bytes[offset + 1] = static_cast<uint8_t>(value >> 8u);
}

void write32(std::vector<uint8_t>& bytes, size_t offset, uint32_t value) {
    bytes[offset] = static_cast<uint8_t>(value);
    bytes[offset + 1] = static_cast<uint8_t>(value >> 8u);
    bytes[offset + 2] = static_cast<uint8_t>(value >> 16u);
    bytes[offset + 3] = static_cast<uint8_t>(value >> 24u);
}

void write64(std::vector<uint8_t>& bytes, size_t offset, uint64_t value) {
    write32(bytes, offset, static_cast<uint32_t>(value));
    write32(bytes, offset + 4, static_cast<uint32_t>(value >> 32u));
}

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

void writeDynamic(std::vector<uint8_t>& bytes, size_t offset, int64_t tag, uint64_t value) {
    write64(bytes, offset, static_cast<uint64_t>(tag));
    write64(bytes, offset + 8, value);
}

uint32_t crc32(std::span<const uint8_t> bytes) {
    uint32_t crc = 0xffffffffu;
    for (const uint8_t byte : bytes) {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit) {
            const uint32_t mask = 0u - (crc & 1u);
            crc = (crc >> 1u) ^ (0xedb88320u & mask);
        }
    }
    return ~crc;
}

std::vector<uint8_t> makeElf(std::string_view soname,
                             const std::vector<std::string>& dependencies) {
    constexpr uint64_t base = 0x10000;
    constexpr size_t dynamicOffset = 0xb0;
    constexpr size_t stringOffset = 0x240;
    constexpr size_t fileSize = 0x600;

    std::string strings(soname);
    strings.push_back('\0');
    std::vector<uint64_t> dependencyOffsets;
    for (const std::string& dependency : dependencies) {
        dependencyOffsets.push_back(strings.size());
        strings.append(dependency);
        strings.push_back('\0');
    }
    const size_t dynamicEntries = 4 + dependencyOffsets.size();
    const size_t dynamicSize = dynamicEntries * 16;
    assert(dynamicOffset + dynamicSize <= stringOffset);
    assert(stringOffset + strings.size() <= fileSize);

    std::vector<uint8_t> bytes(fileSize, 0);
    bytes[0] = 0x7f;
    bytes[1] = 'E';
    bytes[2] = 'L';
    bytes[3] = 'F';
    bytes[4] = 2;
    bytes[5] = 1;
    bytes[6] = 1;
    write16(bytes, 16, 3);
    write16(bytes, 18, 183);
    write32(bytes, 20, 1);
    write64(bytes, 32, 64);
    write16(bytes, 52, 64);
    write16(bytes, 54, 56);
    write16(bytes, 56, 2);

    size_t ph = 64;
    write32(bytes, ph, 1);
    write32(bytes, ph + 4, 5);
    write64(bytes, ph + 16, base);
    write64(bytes, ph + 24, base);
    write64(bytes, ph + 32, fileSize);
    write64(bytes, ph + 40, fileSize);
    write64(bytes, ph + 48, 0x1000);

    ph += 56;
    write32(bytes, ph, 2);
    write32(bytes, ph + 4, 6);
    write64(bytes, ph + 8, dynamicOffset);
    write64(bytes, ph + 16, base + dynamicOffset);
    write64(bytes, ph + 24, base + dynamicOffset);
    write64(bytes, ph + 32, dynamicSize);
    write64(bytes, ph + 40, dynamicSize);
    write64(bytes, ph + 48, 8);

    size_t dyn = dynamicOffset;
    writeDynamic(bytes, dyn, 5, base + stringOffset); dyn += 16;
    writeDynamic(bytes, dyn, 10, strings.size()); dyn += 16;
    writeDynamic(bytes, dyn, 14, 0); dyn += 16;
    for (const uint64_t offset : dependencyOffsets) {
        writeDynamic(bytes, dyn, 1, offset);
        dyn += 16;
    }
    writeDynamic(bytes, dyn, 0, 0);
    std::copy(strings.begin(), strings.end(), bytes.begin() + stringOffset);
    return bytes;
}

struct ArchiveEntry {
    std::string name;
    std::vector<uint8_t> data;
    uint32_t localOffset = 0;
    uint32_t crc = 0;
};

std::vector<uint8_t> makeArchive(std::vector<ArchiveEntry> entries) {
    std::vector<uint8_t> bytes;
    for (auto& entry : entries) {
        entry.localOffset = static_cast<uint32_t>(bytes.size());
        entry.crc = crc32(entry.data);
        append32(bytes, 0x04034b50u);
        append16(bytes, 20);
        append16(bytes, 0);
        append16(bytes, 0);
        append16(bytes, 0);
        append16(bytes, 0);
        append32(bytes, entry.crc);
        append32(bytes, static_cast<uint32_t>(entry.data.size()));
        append32(bytes, static_cast<uint32_t>(entry.data.size()));
        append16(bytes, static_cast<uint16_t>(entry.name.size()));
        append16(bytes, 0);
        bytes.insert(bytes.end(), entry.name.begin(), entry.name.end());
        bytes.insert(bytes.end(), entry.data.begin(), entry.data.end());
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
        append32(bytes, static_cast<uint32_t>(entry.data.size()));
        append32(bytes, static_cast<uint32_t>(entry.data.size()));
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

std::filesystem::path writeArchive(std::string_view stem, std::vector<ArchiveEntry> entries) {
    const auto path = std::filesystem::temp_directory_path() /
        (std::string("mosaic-") + std::string(stem) + ".apk");
    const auto bytes = makeArchive(std::move(entries));
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    return path;
}

size_t findLibrary(const mosaic::android::AndroidNativeLinkPlan& plan,
                   std::string_view soname) {
    for (size_t index = 0; index < plan.libraries.size(); ++index) {
        if (plan.libraries[index].soname == soname) return index;
    }
    assert(false && "expected native library not found");
    return 0;
}

}  // namespace

int main() {
    using namespace mosaic::android;

    const std::vector<uint8_t> empty;
    const auto validPath = writeArchive("android-native-linker", {
        {"AndroidManifest.xml", empty},
        {"lib/arm64-v8a/libroot.so", makeElf("libroot.so", {"libhelper.so", "libc.so"})},
        {"lib/arm64-v8a/libhelper.so", makeElf("libhelper.so", {"liblog.so"})},
    });
    ApkPackageInfo package;
    assert(inspectApk(validPath, package));

    AndroidNativeLinkPlan plan;
    assert(buildAndroidNativeLinkPlan(validPath, package, ApkAbi::Arm64V8a, plan));
    assert(plan.readyToLoad());
    assert(plan.libraries.size() == 2);
    assert(plan.loadGroups.size() == 2);
    assert(plan.platformDependencies == std::vector<std::string>({"libc.so", "liblog.so"}));
    assert(plan.unresolvedDependencies.empty());

    const size_t root = findLibrary(plan, "libroot.so");
    const size_t helper = findLibrary(plan, "libhelper.so");
    assert(plan.loadGroups[0].libraryIndices.size() == 1);
    assert(plan.loadGroups[0].libraryIndices[0] == helper);
    assert(!plan.loadGroups[0].cyclic);
    assert(plan.loadGroups[1].libraryIndices.size() == 1);
    assert(plan.loadGroups[1].libraryIndices[0] == root);
    assert(!plan.loadGroups[1].cyclic);
    assert(plan.libraries[root].dependencies[0].kind == AndroidNativeDependencyKind::Packaged);
    assert(plan.libraries[root].dependencies[0].packagedLibraryIndex == helper);
    assert(plan.libraries[root].dependencies[1].kind == AndroidNativeDependencyKind::Platform);
    std::filesystem::remove(validPath);

    const auto cyclePath = writeArchive("android-native-linker-cycle", {
        {"AndroidManifest.xml", empty},
        {"lib/arm64-v8a/liba.so", makeElf("liba.so", {"libb.so"})},
        {"lib/arm64-v8a/libb.so", makeElf("libb.so", {"liba.so"})},
    });
    ApkPackageInfo cyclePackage;
    assert(inspectApk(cyclePath, cyclePackage));
    AndroidNativeLinkPlan cyclePlan;
    assert(buildAndroidNativeLinkPlan(cyclePath, cyclePackage, ApkAbi::Arm64V8a, cyclePlan));
    assert(cyclePlan.readyToLoad());
    assert(cyclePlan.loadGroups.size() == 1);
    assert(cyclePlan.loadGroups[0].cyclic);
    assert(cyclePlan.loadGroups[0].libraryIndices.size() == 2);
    std::filesystem::remove(cyclePath);

    const auto unresolvedPath = writeArchive("android-native-linker-unresolved", {
        {"AndroidManifest.xml", empty},
        {"lib/arm64-v8a/libroot.so", makeElf("libroot.so", {"libvendor_missing.so"})},
    });
    ApkPackageInfo unresolvedPackage;
    assert(inspectApk(unresolvedPath, unresolvedPackage));
    AndroidNativeLinkPlan unresolvedPlan;
    assert(buildAndroidNativeLinkPlan(unresolvedPath, unresolvedPackage,
                                      ApkAbi::Arm64V8a, unresolvedPlan));
    assert(!unresolvedPlan.readyToLoad());
    assert(unresolvedPlan.unresolvedDependencies ==
           std::vector<std::string>({"libvendor_missing.so"}));
    assert(unresolvedPlan.libraries[0].dependencies[0].kind ==
           AndroidNativeDependencyKind::Unresolved);
    std::filesystem::remove(unresolvedPath);

    AndroidNativeLinkPlan wrongAbi;
    const auto wrongAbiStatus = buildAndroidNativeLinkPlan(
        std::filesystem::path("unused.apk"), package, ApkAbi::X86_64, wrongAbi);
    assert(!wrongAbiStatus);
    assert(wrongAbiStatus.code == mosaic::core::StatusCode::Unsupported);

    assert(isMosaicAndroidPlatformLibrary("libandroid.so"));
    assert(isMosaicAndroidPlatformLibrary("libvulkan.so"));
    assert(!isMosaicAndroidPlatformLibrary("libc++_shared.so"));
    return 0;
}
