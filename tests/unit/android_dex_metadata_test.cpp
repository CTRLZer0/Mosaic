/*
 * Mosaic — DEX metadata resolver contract tests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: builds a compact but structurally valid DEX class and verifies
 *         class/prototype/class_data resolution through executable code_item.
 * Changelog:
 * - 2026-08-31: cover arbitrary method_idx semantic identity resolution.
 * - 2026-08-31: fix synthetic type_list sizing before indexed writes.
 * - 2026-08-31: initial launcher onCreate resolution contract.
 */
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <zlib.h>

#include <mosaic/android/DexFile.h>
#include <mosaic/android/DexInterpreter.h>
#include <mosaic/android/DexMetadata.h>

#include "TestSupport.h"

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

void appendUleb128(std::vector<uint8_t>& bytes, uint32_t value) {
    do {
        uint8_t byte = static_cast<uint8_t>(value & 0x7fu);
        value >>= 7u;
        if (value != 0) byte |= 0x80u;
        bytes.push_back(byte);
    } while (value != 0);
}

uint32_t appendAsciiDexString(std::vector<uint8_t>& bytes, std::string_view value) {
    const uint32_t offset = static_cast<uint32_t>(bytes.size());
    appendUleb128(bytes, static_cast<uint32_t>(value.size()));
    bytes.insert(bytes.end(), value.begin(), value.end());
    bytes.push_back(0);
    return offset;
}

void align4(std::vector<uint8_t>& bytes) {
    while ((bytes.size() & 3u) != 0) bytes.push_back(0);
}

uint32_t checksum(std::span<const uint8_t> bytes) {
    return static_cast<uint32_t>(adler32(
        adler32(0L, Z_NULL, 0), reinterpret_cast<const Bytef*>(bytes.data()),
        static_cast<uInt>(bytes.size())));
}

std::vector<uint8_t> makeLifecycleDex() {
    constexpr uint32_t stringIdsOffset = 0x70;
    constexpr uint32_t typeIdsOffset = 0x88;
    constexpr uint32_t protoIdsOffset = 0x98;
    constexpr uint32_t methodIdsOffset = 0xa4;
    constexpr uint32_t classDefsOffset = 0xac;
    constexpr uint32_t dataOffset = 0xcc;
    constexpr uint32_t codeOffset = 0x180;
    constexpr uint32_t finalSize = 0x194;

    std::vector<uint8_t> bytes(dataOffset, 0);
    bytes[0] = 'd'; bytes[1] = 'e'; bytes[2] = 'x'; bytes[3] = '\n';
    bytes[4] = '0'; bytes[5] = '3'; bytes[6] = '9'; bytes[7] = 0;
    write32(bytes, 36, 0x70);
    write32(bytes, 40, 0x12345678u);

    write32(bytes, 56, 6);
    write32(bytes, 60, stringIdsOffset);
    write32(bytes, 64, 4);
    write32(bytes, 68, typeIdsOffset);
    write32(bytes, 72, 1);
    write32(bytes, 76, protoIdsOffset);
    write32(bytes, 80, 0);
    write32(bytes, 84, 0);
    write32(bytes, 88, 1);
    write32(bytes, 92, methodIdsOffset);
    write32(bytes, 96, 1);
    write32(bytes, 100, classDefsOffset);

    const std::vector<std::string> strings = {
        "Lcom/example/MainActivity;",
        "Landroid/app/Activity;",
        "onCreate",
        "V",
        "Landroid/os/Bundle;",
        "VL",
    };
    for (size_t index = 0; index < strings.size(); ++index) {
        const uint32_t stringDataOffset = appendAsciiDexString(bytes, strings[index]);
        write32(bytes, stringIdsOffset + index * 4u, stringDataOffset);
    }

    align4(bytes);
    const uint32_t parametersOffset = static_cast<uint32_t>(bytes.size());
    bytes.resize(parametersOffset + 8, 0);
    write32(bytes, parametersOffset, 1);
    write16(bytes, parametersOffset + 4, 3);  // Bundle type_idx.

    const uint32_t classDataOffset = static_cast<uint32_t>(bytes.size());
    appendUleb128(bytes, 0);  // static_fields_size
    appendUleb128(bytes, 0);  // instance_fields_size
    appendUleb128(bytes, 0);  // direct_methods_size
    appendUleb128(bytes, 1);  // virtual_methods_size
    appendUleb128(bytes, 0);  // method_idx_diff -> method_id[0]
    appendUleb128(bytes, 1);  // public
    appendUleb128(bytes, codeOffset);

    require(bytes.size() < codeOffset, "synthetic class_data fits before code_item");
    bytes.resize(finalSize, 0);

    // type_ids: MainActivity, Activity, void, Bundle.
    write32(bytes, typeIdsOffset + 0, 0);
    write32(bytes, typeIdsOffset + 4, 1);
    write32(bytes, typeIdsOffset + 8, 3);
    write32(bytes, typeIdsOffset + 12, 4);

    // proto_id: shorty "VL", return V, parameters (Bundle).
    write32(bytes, protoIdsOffset + 0, 5);
    write32(bytes, protoIdsOffset + 4, 2);
    write32(bytes, protoIdsOffset + 8, parametersOffset);

    // method_id: MainActivity.onCreate(Bundle)V.
    write16(bytes, methodIdsOffset + 0, 0);
    write16(bytes, methodIdsOffset + 2, 0);
    write32(bytes, methodIdsOffset + 4, 2);

    // class_def for MainActivity extends android.app.Activity.
    write32(bytes, classDefsOffset + 0, 0);
    write32(bytes, classDefsOffset + 4, 1);
    write32(bytes, classDefsOffset + 8, 1);
    write32(bytes, classDefsOffset + 12, 0);
    write32(bytes, classDefsOffset + 16, 0xffffffffu);
    write32(bytes, classDefsOffset + 20, 0);
    write32(bytes, classDefsOffset + 24, classDataOffset);
    write32(bytes, classDefsOffset + 28, 0);

    // code_item: two incoming registers (`this`, Bundle), return-void.
    write16(bytes, codeOffset + 0, 2);
    write16(bytes, codeOffset + 2, 2);
    write16(bytes, codeOffset + 4, 0);
    write16(bytes, codeOffset + 6, 0);
    write32(bytes, codeOffset + 8, 0);
    write32(bytes, codeOffset + 12, 1);
    write16(bytes, codeOffset + 16, 0x000e);

    write32(bytes, 32, static_cast<uint32_t>(bytes.size()));
    write32(bytes, 104, finalSize - dataOffset);
    write32(bytes, 108, dataOffset);
    write32(bytes, 8, checksum(std::span<const uint8_t>(bytes).subspan(12)));
    return bytes;
}

}  // namespace

int main() {
    using namespace mosaic;
    using namespace mosaic::android;

    auto dex = makeLifecycleDex();
    DexFileInfo info;
    require(static_cast<bool>(inspectDex(dex, info)) && info.classCount == 1 &&
                info.methodCount == 1 && info.checksumVerified,
            "synthetic launcher DEX passes the normal structural verifier");

    std::string descriptor;
    require(static_cast<bool>(makeDexTypeDescriptor("com.example.MainActivity", descriptor)) &&
                descriptor == "Lcom/example/MainActivity;",
            "Android binary class name converts to canonical DEX descriptor");

    DexClassDefinition klass;
    require(static_cast<bool>(findDexClassDefinition(dex, descriptor, klass)) &&
                klass.descriptor == descriptor &&
                klass.superclassDescriptor == "Landroid/app/Activity;" &&
                klass.classDataOffset != 0,
            "class_def lookup preserves launcher superclass and class_data identity");

    DexMethodReference reference;
    require(static_cast<bool>(resolveDexMethodReference(dex, 0, reference)) &&
                reference.methodIndex == 0 && reference.classDescriptor == descriptor &&
                reference.name == "onCreate" &&
                reference.prototypeDescriptor == "(Landroid/os/Bundle;)V",
            "method_idx resolves to class, name and exact prototype for invoke dispatch");
    DexMethodReference invalidReference;
    const auto invalidReferenceStatus = resolveDexMethodReference(dex, 1, invalidReference);
    require(!static_cast<bool>(invalidReferenceStatus) &&
                invalidReferenceStatus.code == core::StatusCode::InvalidFormat,
            "method_idx outside method_ids fails closed");

    DexMethodDefinition onCreate;
    require(static_cast<bool>(findDexDefinedMethod(
                dex, descriptor, "onCreate", "(Landroid/os/Bundle;)V", onCreate)) &&
                onCreate.methodIndex == 0 && !onCreate.direct &&
                onCreate.codeOffset == 0x180 &&
                onCreate.prototypeDescriptor == "(Landroid/os/Bundle;)V",
            "launcher onCreate resolves through method_id/proto/class_data to code_off");

    DexCodeItemView code;
    require(static_cast<bool>(parseDexCodeItem(dex, onCreate.codeOffset, code)) &&
                code.registersSize == 2 && code.insSize == 2,
            "resolved method code_off feeds the existing DEX code_item reader");
    DexFrame frame;
    DexInterpreterOutcome outcome;
    require(static_cast<bool>(interpretDexCode(code, frame, 8, outcome)) &&
                outcome.exit == DexInterpreterExit::Returned &&
                outcome.result.kind == DexValueKind::Void,
            "resolved launcher bytecode executes through the baseline interpreter");

    DexMethodDefinition wrongPrototype;
    const auto missing = findDexDefinedMethod(
        dex, descriptor, "onCreate", "()V", wrongPrototype);
    require(!static_cast<bool>(missing) && missing.code == core::StatusCode::NotFound,
            "method lookup is prototype-exact rather than name-only");

    std::string invalidDescriptor;
    require(!static_cast<bool>(makeDexTypeDescriptor("com..example.MainActivity", invalidDescriptor)),
            "malformed binary class names fail before table lookup");

    // Corrupt the encoded method index while preserving the DEX checksum. The
    // resolver must reject class_data that escapes method_ids rather than
    // trusting the cumulative ULEB128 index.
    auto malformed = dex;
    const uint32_t classDataOffset = klass.classDataOffset;
    malformed[classDataOffset + 4] = 2;  // method_idx_diff; method_ids_size is one.
    write32(malformed, 8, checksum(std::span<const uint8_t>(malformed).subspan(12)));
    DexMethodDefinition malformedMethod;
    const auto malformedStatus = findDexDefinedMethod(
        malformed, descriptor, "onCreate", "(Landroid/os/Bundle;)V", malformedMethod);
    require(!static_cast<bool>(malformedStatus) &&
                malformedStatus.code == core::StatusCode::InvalidFormat,
            "encoded class_data method indexes are bounds checked");

    return 0;
}
