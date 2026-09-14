/*
 * Mosaic — Android bytecode-driven UI execution tests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: executes a minimal Activity that constructs TextView from DEX,
 *         assigns a literal String and installs it through setContentView.
 * Changelog:
 * - 2026-08-31: initial semantic Activity content contract.
 */
#include <algorithm>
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
#include <mosaic/android/AndroidResources.h>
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
    size_t offset = 0;
    while (offset < bytes.size()) {
        const size_t count = std::min<size_t>(bytes.size() - offset,
                                              std::numeric_limits<uInt>::max());
        value = adler32(value,
                        reinterpret_cast<const Bytef*>(bytes.data() + offset),
                        static_cast<uInt>(count));
        offset += count;
    }
    return static_cast<uint32_t>(value);
}

uint32_t crc(const std::vector<uint8_t>& data) {
    uLong value = crc32(0L, Z_NULL, 0);
    size_t offset = 0;
    while (offset < data.size()) {
        const size_t count = std::min<size_t>(data.size() - offset,
                                              std::numeric_limits<uInt>::max());
        value = crc32(value,
                      reinterpret_cast<const Bytef*>(data.data() + offset),
                      static_cast<uInt>(count));
        offset += count;
    }
    return static_cast<uint32_t>(value);
}

std::vector<uint8_t> makeUiDex() {
    constexpr uint32_t stringIdsOffset = 0x70;
    constexpr uint32_t typeIdsOffset = 0xa8;
    constexpr uint32_t protoIdsOffset = 0xc8;
    constexpr uint32_t methodIdsOffset = 0xf8;
    constexpr uint32_t classDefsOffset = 0x120;
    constexpr uint32_t dataOffset = 0x140;
    constexpr uint32_t codeOffset = 0x280;
    constexpr uint32_t finalSize = 0x2b4;

    const std::vector<std::string> strings = {
        "Lcom/example/MainActivity;",       // 0
        "Landroid/app/Activity;",           // 1
        "onCreate",                         // 2
        "V",                                // 3
        "Landroid/os/Bundle;",              // 4
        "VL",                               // 5 shorty for one reference argument
        "Landroid/content/Context;",        // 6
        "Landroid/widget/TextView;",        // 7
        "<init>",                            // 8
        "Ljava/lang/CharSequence;",         // 9
        "setText",                          // 10
        "Landroid/view/View;",              // 11
        "setContentView",                   // 12
        "Hello Mosaic",                     // 13 literal
    };

    std::vector<uint8_t> bytes(dataOffset, 0);
    bytes[0] = 'd'; bytes[1] = 'e'; bytes[2] = 'x'; bytes[3] = '\n';
    bytes[4] = '0'; bytes[5] = '3'; bytes[6] = '9'; bytes[7] = 0;
    write32(bytes, 36, 0x70);
    write32(bytes, 40, 0x12345678u);
    write32(bytes, 56, static_cast<uint32_t>(strings.size()));
    write32(bytes, 60, stringIdsOffset);
    write32(bytes, 64, 8); write32(bytes, 68, typeIdsOffset);
    write32(bytes, 72, 4); write32(bytes, 76, protoIdsOffset);
    write32(bytes, 80, 0); write32(bytes, 84, 0);
    write32(bytes, 88, 5); write32(bytes, 92, methodIdsOffset);
    write32(bytes, 96, 1); write32(bytes, 100, classDefsOffset);

    for (size_t index = 0; index < strings.size(); ++index) {
        const uint32_t offset = appendDexString(bytes, strings[index]);
        write32(bytes, stringIdsOffset + index * 4u, offset);
    }

    align4(bytes);
    const uint32_t bundleParams = static_cast<uint32_t>(bytes.size());
    bytes.resize(bytes.size() + 8, 0);
    write32(bytes, bundleParams, 1); write16(bytes, bundleParams + 4, 3);
    const uint32_t contextParams = static_cast<uint32_t>(bytes.size());
    bytes.resize(bytes.size() + 8, 0);
    write32(bytes, contextParams, 1); write16(bytes, contextParams + 4, 4);
    const uint32_t charSequenceParams = static_cast<uint32_t>(bytes.size());
    bytes.resize(bytes.size() + 8, 0);
    write32(bytes, charSequenceParams, 1); write16(bytes, charSequenceParams + 4, 6);
    const uint32_t viewParams = static_cast<uint32_t>(bytes.size());
    bytes.resize(bytes.size() + 8, 0);
    write32(bytes, viewParams, 1); write16(bytes, viewParams + 4, 7);

    const uint32_t classDataOffset = static_cast<uint32_t>(bytes.size());
    appendUleb128(bytes, 0);
    appendUleb128(bytes, 0);
    appendUleb128(bytes, 0);
    appendUleb128(bytes, 1);
    appendUleb128(bytes, 1);  // method_id[1] MainActivity.onCreate
    appendUleb128(bytes, 1);  // public
    appendUleb128(bytes, codeOffset);

    require(bytes.size() < codeOffset, "UI DEX metadata fits before code_item");
    bytes.resize(finalSize, 0);

    // type_ids: MainActivity, Activity, V, Bundle, Context, TextView,
    // CharSequence and View.
    const uint32_t typeStringIndexes[] = {0, 1, 3, 4, 6, 7, 9, 11};
    for (size_t index = 0; index < 8; ++index) {
        write32(bytes, typeIdsOffset + index * 4u, typeStringIndexes[index]);
    }

    // Four one-reference-argument void prototypes.
    const uint32_t parameterOffsets[] = {
        bundleParams, contextParams, charSequenceParams, viewParams
    };
    for (size_t index = 0; index < 4; ++index) {
        write32(bytes, protoIdsOffset + index * 12u + 0, 5);  // "VL"
        write32(bytes, protoIdsOffset + index * 12u + 4, 2);  // V
        write32(bytes, protoIdsOffset + index * 12u + 8, parameterOffsets[index]);
    }

    // method@0 Activity.onCreate(Bundle)V
    write16(bytes, methodIdsOffset + 0, 1); write16(bytes, methodIdsOffset + 2, 0);
    write32(bytes, methodIdsOffset + 4, 2);
    // method@1 MainActivity.onCreate(Bundle)V (defined)
    write16(bytes, methodIdsOffset + 8, 0); write16(bytes, methodIdsOffset + 10, 0);
    write32(bytes, methodIdsOffset + 12, 2);
    // method@2 TextView.<init>(Context)V
    write16(bytes, methodIdsOffset + 16, 5); write16(bytes, methodIdsOffset + 18, 1);
    write32(bytes, methodIdsOffset + 20, 8);
    // method@3 TextView.setText(CharSequence)V
    write16(bytes, methodIdsOffset + 24, 5); write16(bytes, methodIdsOffset + 26, 2);
    write32(bytes, methodIdsOffset + 28, 10);
    // method@4 Activity.setContentView(View)V
    write16(bytes, methodIdsOffset + 32, 1); write16(bytes, methodIdsOffset + 34, 3);
    write32(bytes, methodIdsOffset + 36, 12);

    write32(bytes, classDefsOffset + 0, 0);
    write32(bytes, classDefsOffset + 4, 1);
    write32(bytes, classDefsOffset + 8, 1);
    write32(bytes, classDefsOffset + 12, 0);
    write32(bytes, classDefsOffset + 16, 0xffffffffu);
    write32(bytes, classDefsOffset + 20, 0);
    write32(bytes, classDefsOffset + 24, classDataOffset);
    write32(bytes, classDefsOffset + 28, 0);

    // v0/v1 are locals, p0/p1 are v2/v3.
    write16(bytes, codeOffset + 0, 4);  // registers_size
    write16(bytes, codeOffset + 2, 2);  // ins_size
    write16(bytes, codeOffset + 4, 2);  // outs_size
    write16(bytes, codeOffset + 6, 0);
    write32(bytes, codeOffset + 8, 0);
    write32(bytes, codeOffset + 12, 17); // insns_size in 16-bit units

    size_t cursor = codeOffset + 16;
    auto emit = [&](uint16_t word) { write16(bytes, cursor, word); cursor += 2; };
    emit(0x206f); emit(0); emit(0x0032);   // invoke-super {v2,v3}, method@0
    emit(0x0022); emit(5);                 // new-instance v0, TextView
    emit(0x2070); emit(2); emit(0x0020);   // invoke-direct {v0,v2}, method@2
    emit(0x011a); emit(13);                // const-string v1, "Hello Mosaic"
    emit(0x206e); emit(3); emit(0x0010);   // invoke-virtual {v0,v1}, setText
    emit(0x206e); emit(4); emit(0x0002);   // invoke-virtual {v2,v0}, setContentView
    emit(0x000e);                          // return-void
    require(cursor == codeOffset + 16 + 34, "UI DEX instruction stream size matches code_item");

    write32(bytes, 32, static_cast<uint32_t>(bytes.size()));
    write32(bytes, 104, finalSize - dataOffset);
    write32(bytes, 108, dataOffset);
    write32(bytes, 8, adler(std::span<const uint8_t>(bytes).subspan(12)));
    return bytes;
}

std::vector<uint8_t> makeStoredApk(std::string_view name, const std::vector<uint8_t>& data) {
    std::vector<uint8_t> bytes;
    const uint32_t checksum = crc(data);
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
    append32(bytes, 0); append32(bytes, 0);
    bytes.insert(bytes.end(), name.begin(), name.end());
    const uint32_t centralSize = static_cast<uint32_t>(bytes.size()) - centralOffset;

    append32(bytes, 0x06054b50u);
    append16(bytes, 0); append16(bytes, 0); append16(bytes, 1); append16(bytes, 1);
    append32(bytes, centralSize); append32(bytes, centralOffset); append16(bytes, 0);
    return bytes;
}

std::filesystem::path writeApk(const std::vector<uint8_t>& bytes) {
    const auto path = std::filesystem::temp_directory_path() /
        "mosaic-android-execution-ui-test.apk";
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    return path;
}

}  // namespace

int main() {
    using namespace mosaic;
    using namespace mosaic::android;

    const auto frameworkOK = decodeAndroidResourceID(0x0104000au);
    require(frameworkOK.package == 0x01u && frameworkOK.type == 0x04u &&
                frameworkOK.entry == 0x000au,
            "Android resource IDs preserve package/type/entry identity");
    std::string frameworkText;
    require(static_cast<bool>(resolveAndroidFrameworkString(0x0104000au, frameworkText)) &&
                frameworkText == "OK",
            "public android.R.string.ok resolves without a device framework-res.apk");

    const auto dex = makeUiDex();
    DexFileInfo info;
    require(static_cast<bool>(inspectDex(dex, info)) &&
                info.classCount == 1 && info.methodCount == 5,
            "bytecode-driven UI fixture is a valid DEX");

    DexMethodDefinition onCreate;
    require(static_cast<bool>(findDexDefinedMethod(
                dex, "Lcom/example/MainActivity;", "onCreate",
                "(Landroid/os/Bundle;)V", onCreate)) && onCreate.codeOffset == 0x280,
            "UI Activity onCreate resolves to executable code");

    const auto apkPath = writeApk(makeStoredApk("classes.dex", dex));
    AndroidExecutionConfig config;
    config.apkPath = apkPath;
    config.dexEntries = {"classes.dex"};
    std::shared_ptr<AndroidExecutionContext> execution;
    auto status = AndroidExecutionContext::create(std::move(config), nullptr, execution);
    require(static_cast<bool>(status) && execution,
            "UI execution context loads validated DEX from APK");

    AndroidObjectHandle activity = 0;
    require(static_cast<bool>(execution->allocateObject(
                "Lcom/example/MainActivity;", activity)),
            "UI test allocates launcher Activity handle");

    DexApkMethodDefinition method;
    method.dexEntryName = "classes.dex";
    method.method = onCreate;
    status = execution->executeActivityOnCreate(
        "Lcom/example/MainActivity;", method, activity, 0);
    require(static_cast<bool>(status),
            "Activity bytecode builds TextView and installs it as content");

    const auto contentHandle = execution->contentViewHandle();
    const auto* content = execution->object(contentHandle);
    require(contentHandle != 0 && content != nullptr &&
                content->kind == AndroidObjectKind::TextView,
            "setContentView selects the bytecode-created TextView");
    require(execution->contentViewText() == "Hello Mosaic",
            "const-string and TextView.setText preserve literal content end to end");

    std::filesystem::remove(apkPath);
    return 0;
}
