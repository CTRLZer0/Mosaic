/*
 * Mosaic — DEX native-method invocation boundary contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Verifies ACC_NATIVE dispatch, weak invoker lifetime and fail-closed
 *         treatment of abstract/malformed code-less DEX methods.
 * Changelog:
 * - 2026-09-01: make contract includes explicit for warnings-as-errors builds.
 * - 2026-09-01: initial native invocation boundary coverage.
 */
#include <mosaic/android/AndroidExecution.h>
#include <mosaic/android/AndroidNativeMethodInvoker.h>

#include <zlib.h>

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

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

void write32(std::vector<uint8_t>& bytes, size_t offset, uint32_t value) {
    bytes[offset] = static_cast<uint8_t>(value);
    bytes[offset + 1] = static_cast<uint8_t>(value >> 8u);
    bytes[offset + 2] = static_cast<uint8_t>(value >> 16u);
    bytes[offset + 3] = static_cast<uint8_t>(value >> 24u);
}

uint32_t adler(std::span<const uint8_t> bytes) {
    return static_cast<uint32_t>(adler32(
        adler32(0L, Z_NULL, 0), reinterpret_cast<const Bytef*>(bytes.data()),
        static_cast<uInt>(bytes.size())));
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

std::vector<uint8_t> makeMinimalDex() {
    std::vector<uint8_t> bytes(0x70, 0);
    bytes[0] = 'd'; bytes[1] = 'e'; bytes[2] = 'x'; bytes[3] = '\n';
    bytes[4] = '0'; bytes[5] = '3'; bytes[6] = '9'; bytes[7] = 0;
    write32(bytes, 32, static_cast<uint32_t>(bytes.size()));
    write32(bytes, 36, 0x70);
    write32(bytes, 40, 0x12345678u);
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

class FakeInvoker final : public mosaic::android::AndroidNativeMethodInvoker {
public:
    mosaic::core::Status invokeNativeMethod(
        const mosaic::android::DexMethodDefinition& method,
        std::span<const mosaic::android::DexRegister> incomingWords,
        mosaic::android::DexResult& result) override {
        ++calls;
        lastName = method.name;
        words.assign(incomingWords.begin(), incomingWords.end());
        result.kind = mosaic::android::DexValueKind::Int32;
        result.bits = 0x1234u;
        return mosaic::core::Status::ok();
    }

    int calls = 0;
    std::string lastName;
    std::vector<mosaic::android::DexRegister> words;
};

}  // namespace

int main() {
    using namespace mosaic::android;

    const auto dex = makeMinimalDex();
    const auto apk = makeStoredApk("classes.dex", dex);
    const auto path = std::filesystem::temp_directory_path() /
        "mosaic-android-native-invoker-test.apk";
    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(reinterpret_cast<const char*>(apk.data()),
                     static_cast<std::streamsize>(apk.size()));
    }

    AndroidExecutionConfig config;
    config.apkPath = path;
    config.dexEntries = {"classes.dex"};
    std::shared_ptr<AndroidExecutionContext> execution;
    assert(AndroidExecutionContext::create(std::move(config), nullptr, execution));

    DexMethodDefinition method;
    method.accessFlags = 0x0100u;  // ACC_NATIVE
    method.codeOffset = 0;
    method.classDescriptor = "Lcom/example/Native;";
    method.name = "nativeAdd";
    method.prototypeDescriptor = "(II)I";

    auto invoker = std::make_shared<FakeInvoker>();
    execution->setNativeMethodInvoker(invoker);
    const DexRegister words[] = {7u, 9u};
    DexResult result;
    auto status = execution->executeDefinedMethod("classes.dex", method, words, result);
    assert(status);
    assert(invoker->calls == 1);
    assert(invoker->lastName == "nativeAdd");
    assert(invoker->words == std::vector<DexRegister>({7u, 9u}));
    assert(result.kind == DexValueKind::Int32 && result.bits == 0x1234u);

    // Execution keeps only a weak provider reference, preventing JNI/runtime
    // ownership cycles and failing closed after provider teardown.
    invoker.reset();
    status = execution->executeDefinedMethod("classes.dex", method, words, result);
    assert(!status && status.code == mosaic::core::StatusCode::Unsupported);

    auto replacement = std::make_shared<FakeInvoker>();
    execution->setNativeMethodInvoker(replacement);

    DexMethodDefinition malformedNative = method;
    malformedNative.codeOffset = 0x100;
    status = execution->executeDefinedMethod("classes.dex", malformedNative, words, result);
    assert(!status && status.code == mosaic::core::StatusCode::InvalidFormat);
    assert(replacement->calls == 0);

    DexMethodDefinition abstractNative = method;
    abstractNative.accessFlags |= 0x0400u;  // ACC_ABSTRACT
    status = execution->executeDefinedMethod("classes.dex", abstractNative, words, result);
    assert(!status && status.code == mosaic::core::StatusCode::Unsupported);
    assert(replacement->calls == 0);

    DexMethodDefinition missingCode = method;
    missingCode.accessFlags = 0;
    status = execution->executeDefinedMethod("classes.dex", missingCode, words, result);
    assert(!status && status.code == mosaic::core::StatusCode::InvalidFormat);
    assert(replacement->calls == 0);

    std::filesystem::remove(path);
    return 0;
}
