/*
 * Mosaic — Android interpreted execution tests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: executes a synthetic MainActivity.onCreate that invokes the AOSP
 *         Activity framework boundary, proving metadata -> call frame -> DEX
 *         interpreter -> semantic dispatch -> return end to end.
 * Changelog:
 * - 2026-08-31: initial launcher bytecode execution contract.
 */
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <zlib.h>

#include <mosaic/android/AndroidExecution.h>
#include <mosaic/android/DexFile.h>
#include <mosaic/android/DexMetadata.h>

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

void appendUleb128(std::vector<uint8_t>& bytes, uint32_t value) {
    do {
        uint8_t byte = static_cast<uint8_t>(value & 0x7fu);
        value >>= 7u;
        if (value != 0) byte |= 0x80u;
        bytes.push_back(byte);
    } while (value != 0);
}

uint32_t appendDexString(std::vector<uint8_t>& bytes, std::string_view value) {
    const uint32_t offset = static_cast<uint32_t>(bytes.size());
    appendUleb128(bytes, static_cast<uint32_t>(value.size()));
    bytes.insert(bytes.end(), value.begin(), value.end());
    bytes.push_back(0);
    return offset;
}

void align4(std::vector<uint8_t>& bytes) {
    while ((bytes.size() & 3u) != 0) bytes.push_back(0);
}

uint32_t adler(std::span<const uint8_t> bytes) {
    uLong value = adler32(0L, Z_NULL, 0);
    value = adler32(value, reinterpret_cast<const Bytef*>(bytes.data()),
                    static_cast<uInt>(bytes.size()));
    return static_cast<uint32_t>(value);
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

std::vector<uint8_t> makeLifecycleDex() {
    constexpr uint32_t stringIdsOffset = 0x70;
    constexpr uint32_t typeIdsOffset = 0x88;
    constexpr uint32_t protoIdsOffset = 0x98;
    constexpr uint32_t methodIdsOffset = 0xa4;
    constexpr uint32_t classDefsOffset = 0xb4;
    constexpr uint32_t dataOffset = 0xd4;
    constexpr uint32_t codeOffset = 0x180;
    constexpr uint32_t finalSize = 0x198;

    std::vector<uint8_t> bytes(dataOffset, 0);
    bytes[0] = 'd'; bytes[1] = 'e'; bytes[2] = 'x'; bytes[3] = '\n';
    bytes[4] = '0'; bytes[5] = '3'; bytes[6] = '9'; bytes[7] = 0;
    write32(bytes, 36, 0x70);
    write32(bytes, 40, 0x12345678u);
    write32(bytes, 56, 6); write32(bytes, 60, stringIdsOffset);
    write32(bytes, 64, 4); write32(bytes, 68, typeIdsOffset);
    write32(bytes, 72, 1); write32(bytes, 76, protoIdsOffset);
    write32(bytes, 80, 0); write32(bytes, 84, 0);
    write32(bytes, 88, 2); write32(bytes, 92, methodIdsOffset);
    write32(bytes, 96, 1); write32(bytes, 100, classDefsOffset);

    const std::vector<std::string> strings = {
        "Lcom/example/MainActivity;",
        "Landroid/app/Activity;",
        "onCreate",
        "V",
        "Landroid/os/Bundle;",
        "VL",
    };
    for (size_t index = 0; index < strings.size(); ++index) {
        const uint32_t offset = appendDexString(bytes, strings[index]);
        write32(bytes, stringIdsOffset + index * 4u, offset);
    }

    align4(bytes);
    const uint32_t parametersOffset = static_cast<uint32_t>(bytes.size());
    bytes.resize(parametersOffset + 8, 0);
    write32(bytes, parametersOffset, 1);
    write16(bytes, parametersOffset + 4, 3);  // Bundle type_idx.

    const uint32_t classDataOffset = static_cast<uint32_t>(bytes.size());
    appendUleb128(bytes, 0);  // static fields
    appendUleb128(bytes, 0);  // instance fields
    appendUleb128(bytes, 0);  // direct methods
    appendUleb128(bytes, 1);  // virtual methods
    appendUleb128(bytes, 1);  // method_idx_diff -> MainActivity.onCreate = method_id[1]
    appendUleb128(bytes, 1);  // public
    appendUleb128(bytes, codeOffset);

    require(bytes.size() < codeOffset, "synthetic lifecycle metadata fits before code");
    bytes.resize(finalSize, 0);

    // type_ids: MainActivity, Activity, void, Bundle.
    write32(bytes, typeIdsOffset + 0, 0);
    write32(bytes, typeIdsOffset + 4, 1);
    write32(bytes, typeIdsOffset + 8, 3);
    write32(bytes, typeIdsOffset + 12, 4);

    // proto_id: (Bundle)V.
    write32(bytes, protoIdsOffset + 0, 5);
    write32(bytes, protoIdsOffset + 4, 2);
    write32(bytes, protoIdsOffset + 8, parametersOffset);

    // method_id[0]: Activity.onCreate(Bundle)V — framework reference only.
    write16(bytes, methodIdsOffset + 0, 1);
    write16(bytes, methodIdsOffset + 2, 0);
    write32(bytes, methodIdsOffset + 4, 2);
    // method_id[1]: MainActivity.onCreate(Bundle)V — defined below.
    write16(bytes, methodIdsOffset + 8, 0);
    write16(bytes, methodIdsOffset + 10, 0);
    write32(bytes, methodIdsOffset + 12, 2);

    write32(bytes, classDefsOffset + 0, 0);
    write32(bytes, classDefsOffset + 4, 1);
    write32(bytes, classDefsOffset + 8, 1);
    write32(bytes, classDefsOffset + 12, 0);
    write32(bytes, classDefsOffset + 16, 0xffffffffu);
    write32(bytes, classDefsOffset + 20, 0);
    write32(bytes, classDefsOffset + 24, classDataOffset);
    write32(bytes, classDefsOffset + 28, 0);

    // code_item: p0/p1 occupy v0/v1; invoke-super {v0,v1}, method@0; return-void.
    write16(bytes, codeOffset + 0, 2);  // registers_size
    write16(bytes, codeOffset + 2, 2);  // ins_size
    write16(bytes, codeOffset + 4, 2);  // outs_size
    write16(bytes, codeOffset + 6, 0);
    write32(bytes, codeOffset + 8, 0);
    write32(bytes, codeOffset + 12, 4);
    write16(bytes, codeOffset + 16, 0x206f);  // invoke-super, A=2
    write16(bytes, codeOffset + 18, 0);       // method@0
    write16(bytes, codeOffset + 20, 0x0010);  // C=v0, D=v1
    write16(bytes, codeOffset + 22, 0x000e);  // return-void

    write32(bytes, 32, static_cast<uint32_t>(bytes.size()));
    write32(bytes, 104, finalSize - dataOffset);
    write32(bytes, 108, dataOffset);
    write32(bytes, 8, adler(std::span<const uint8_t>(bytes).subspan(12)));
    return bytes;
}

std::vector<uint8_t> makeStoredApk(std::string_view name, const std::vector<uint8_t>& data) {
    std::vector<uint8_t> bytes;
    const uint32_t checksum = crc(data);
    const uint32_t localOffset = 0;

    append32(bytes, 0x04034b50u);
    append16(bytes, 20); append16(bytes, 0); append16(bytes, 0);
    append16(bytes, 0); append16(bytes, 0);
    append32(bytes, checksum);
    append32(bytes, static_cast<uint32_t>(data.size()));
    append32(bytes, static_cast<uint32_t>(data.size()));
    append16(bytes, static_cast<uint16_t>(name.size())); append16(bytes, 0);
    bytes.insert(bytes.end(), name.begin(), name.end());
    bytes.insert(bytes.end(), data.begin(), data.end());

    const uint32_t centralOffset = static_cast<uint32_t>(bytes.size());
    append32(bytes, 0x02014b50u);
    append16(bytes, 20); append16(bytes, 20); append16(bytes, 0); append16(bytes, 0);
    append16(bytes, 0); append16(bytes, 0);
    append32(bytes, checksum);
    append32(bytes, static_cast<uint32_t>(data.size()));
    append32(bytes, static_cast<uint32_t>(data.size()));
    append16(bytes, static_cast<uint16_t>(name.size()));
    append16(bytes, 0); append16(bytes, 0); append16(bytes, 0); append16(bytes, 0);
    append32(bytes, 0); append32(bytes, localOffset);
    bytes.insert(bytes.end(), name.begin(), name.end());
    const uint32_t centralSize = static_cast<uint32_t>(bytes.size()) - centralOffset;

    append32(bytes, 0x06054b50u);
    append16(bytes, 0); append16(bytes, 0); append16(bytes, 1); append16(bytes, 1);
    append32(bytes, centralSize); append32(bytes, centralOffset); append16(bytes, 0);
    return bytes;
}

std::filesystem::path writeApk(const std::vector<uint8_t>& bytes) {
    const auto path = std::filesystem::temp_directory_path() / "mosaic-android-execution-test.apk";
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    return path;
}

}  // namespace

int main() {
    using namespace mosaic;
    using namespace mosaic::android;

    const auto dex = makeLifecycleDex();
    DexFileInfo dexInfo;
    require(static_cast<bool>(inspectDex(dex, dexInfo)) && dexInfo.methodCount == 2,
            "execution fixture is a structurally valid DEX");

    DexMethodDefinition onCreate;
    require(static_cast<bool>(findDexDefinedMethod(
                dex, "Lcom/example/MainActivity;", "onCreate",
                "(Landroid/os/Bundle;)V", onCreate)) &&
                onCreate.methodIndex == 1 && onCreate.codeOffset == 0x180,
            "application onCreate resolves independently from framework method reference");

    const auto apkPath = writeApk(makeStoredApk("classes.dex", dex));
    AndroidExecutionConfig config;
    config.apkPath = apkPath;
    config.dexEntries = {"classes.dex"};

    std::shared_ptr<AndroidExecutionContext> execution;
    auto status = AndroidExecutionContext::create(std::move(config), nullptr, execution);
    require(static_cast<bool>(status) && execution && execution->loadedDexCount() == 1,
            "execution context loads and validates package DEX once");

    AndroidObjectHandle activity = 0;
    status = execution->allocateObject("Lcom/example/MainActivity;", activity);
    require(static_cast<bool>(status) && activity != 0 && execution->object(activity) != nullptr,
            "launcher Activity receives a stable non-null guest object handle");

    DexApkMethodDefinition apkMethod;
    apkMethod.dexEntryName = "classes.dex";
    apkMethod.method = onCreate;
    status = execution->executeActivityOnCreate(
        "Lcom/example/MainActivity;", apkMethod, activity, 0);
    require(static_cast<bool>(status),
            "MainActivity.onCreate executes invoke-super Activity.onCreate and returns");

    AndroidObjectHandle wrong = 0;
    require(static_cast<bool>(execution->allocateObject("Lcom/example/Other;", wrong)),
            "second object allocation succeeds");
    status = execution->executeActivityOnCreate(
        "Lcom/example/MainActivity;", apkMethod, wrong, 0);
    require(!static_cast<bool>(status) && status.code == core::StatusCode::InvalidFormat,
            "lifecycle execution rejects a receiver with the wrong runtime class");

    std::filesystem::remove(apkPath);
    return 0;
}
