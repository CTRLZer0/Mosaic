/*
 * Mosaic — JNI reference capability contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/android/AndroidJniReferences.h>

#include <zlib.h>

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <span>
#include <string_view>
#include <thread>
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
std::vector<uint8_t> makeStoredApk(std::string_view name,
                                   const std::vector<uint8_t>& data) {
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
    append16(bytes, 0); append16(bytes, 0); append32(bytes, checksum);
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

}  // namespace

int main() {
    using namespace mosaic::android;

    const auto dex = makeMinimalDex();
    const auto apk = makeStoredApk("classes.dex", dex);
    const auto path = std::filesystem::temp_directory_path() /
        "mosaic-android-jni-references-test.apk";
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

    AndroidObjectHandle firstObject = 0;
    AndroidObjectHandle secondObject = 0;
    assert(execution->allocateObject("Lcom/example/One;", firstObject));
    assert(execution->allocateObject("Lcom/example/Two;", secondObject));

    std::shared_ptr<AndroidJniReferenceTable> references;
    assert(AndroidJniReferenceTable::create(execution, references));

    uint64_t local = 0;
    uint64_t global = 0;
    uint64_t duplicateLocal = 0;
    assert(references->makeObject(firstObject, AndroidJniReferenceStrength::Local, local));
    assert(local != 0);
    assert(references->duplicate(local, AndroidJniReferenceStrength::Global, global));
    assert(global != 0 && global != local);
    assert(references->duplicate(global, AndroidJniReferenceStrength::Local, duplicateLocal));
    assert(duplicateLocal != 0 && duplicateLocal != global);

    bool same = false;
    assert(references->sameObject(local, global, same) && same);
    assert(references->sameObject(global, duplicateLocal, same) && same);

    uint64_t second = 0;
    assert(references->makeObject(secondObject, AndroidJniReferenceStrength::Local, second));
    assert(references->sameObject(local, second, same) && !same);

    AndroidObjectHandle resolved = 0;
    assert(references->resolveObject(global, resolved));
    assert(resolved == firstObject);

    uint64_t klass = 0;
    uint64_t klassGlobal = 0;
    assert(references->makeClass("Lcom/example/One;",
                                 AndroidJniReferenceStrength::Local, klass));
    assert(references->duplicate(klass, AndroidJniReferenceStrength::Global, klassGlobal));
    std::string descriptor;
    assert(references->resolveClass(klassGlobal, descriptor));
    assert(descriptor == "Lcom/example/One;");

    const auto wrongStrength = references->release(global, AndroidJniReferenceStrength::Local);
    assert(!wrongStrength && wrongStrength.code == mosaic::core::StatusCode::InvalidArgument);

    assert(references->globalReferenceCount() == 2);
    references->releaseLocalsForThread(std::this_thread::get_id());
    assert(references->referenceCount() == 2);
    assert(references->globalReferenceCount() == 2);
    assert(!references->resolveObject(local, resolved));
    assert(references->resolveObject(global, resolved) && resolved == firstObject);
    assert(references->resolveClass(klassGlobal, descriptor));

    assert(references->release(global, AndroidJniReferenceStrength::Global));
    assert(references->release(klassGlobal, AndroidJniReferenceStrength::Global));
    assert(references->referenceCount() == 0);

    std::filesystem::remove(path);
    return 0;
}
