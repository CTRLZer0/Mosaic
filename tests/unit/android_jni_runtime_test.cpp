/*
 * Mosaic — JNI runtime ABI/reference contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/android/AndroidJniRuntime.h>
#include <mosaic/android/AndroidNativeLoader.h>

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr uint64_t kGuestBase = 0x10000000ull;

class FakeMemory final : public mosaic::android::AndroidNativeMemoryAccess {
public:
    FakeMemory() : bytes_(4096, 0) {}

    mosaic::core::Status read(uint64_t address,
                              std::span<uint8_t> destination) override {
        if (address < kGuestBase) return notFound();
        const uint64_t offset = address - kGuestBase;
        if (offset > bytes_.size() || destination.size() > bytes_.size() - offset) {
            return notFound();
        }
        std::copy_n(bytes_.data() + static_cast<size_t>(offset),
                    destination.size(), destination.data());
        return mosaic::core::Status::ok();
    }

    mosaic::core::Status write(uint64_t address,
                               std::span<const uint8_t> source) override {
        if (address < kGuestBase) return notFound();
        const uint64_t offset = address - kGuestBase;
        if (offset > bytes_.size() || source.size() > bytes_.size() - offset) {
            return notFound();
        }
        std::copy(source.begin(), source.end(),
                  bytes_.begin() + static_cast<std::ptrdiff_t>(offset));
        return mosaic::core::Status::ok();
    }

    uint64_t putCString(size_t offset, std::string_view value) {
        assert(offset + value.size() + 1 <= bytes_.size());
        std::copy(value.begin(), value.end(), bytes_.begin() + static_cast<std::ptrdiff_t>(offset));
        bytes_[offset + value.size()] = 0;
        return kGuestBase + offset;
    }

private:
    static mosaic::core::Status notFound() {
        return mosaic::core::Status::error(mosaic::core::StatusCode::NotFound,
                                           "fake guest address is unmapped");
    }
    std::vector<uint8_t> bytes_;
};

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
    append16(bytes, 0); append16(bytes, 0); append32(bytes, checksum);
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

template <typename Function>
Function functionAt(void** table, size_t index) {
    Function function = nullptr;
    static_assert(sizeof(function) == sizeof(table[index]));
    std::memcpy(&function, &table[index], sizeof(function));
    return function;
}

}  // namespace

int main() {
    using namespace mosaic::android;

    const auto dex = makeMinimalDex();
    const auto apk = makeStoredApk("classes.dex", dex);
    const auto path = std::filesystem::temp_directory_path() /
        "mosaic-android-jni-runtime-test.apk";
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

    auto nativeNamespace = std::make_shared<AndroidNativeLoadedNamespace>();
    auto memory = std::make_shared<FakeMemory>();
    std::shared_ptr<AndroidJniRuntime> runtime;
    assert(AndroidJniRuntime::create(execution, nativeNamespace, memory, runtime));
    assert(runtime->references());

    uint64_t envAddress = 0;
    assert(runtime->attachCurrentThread(envAddress));
    assert(envAddress != 0);
    auto* envObject = reinterpret_cast<void**>(static_cast<uintptr_t>(envAddress));
    auto** table = static_cast<void**>(*envObject);
    assert(table != nullptr);

    using FindClassFn = void* (*)(void*, const char*);
    using NewRefFn = void* (*)(void*, void*);
    using DeleteRefFn = void (*)(void*, void*);
    using SameFn = uint8_t (*)(void*, void*, void*);

    const auto findClass = functionAt<FindClassFn>(table, 6);
    const auto newGlobalRef = functionAt<NewRefFn>(table, 21);
    const auto deleteGlobalRef = functionAt<DeleteRefFn>(table, 22);
    const auto deleteLocalRef = functionAt<DeleteRefFn>(table, 23);
    const auto isSameObject = functionAt<SameFn>(table, 24);
    const auto newLocalRef = functionAt<NewRefFn>(table, 25);
    assert(findClass && newGlobalRef && deleteGlobalRef && deleteLocalRef &&
           isSameObject && newLocalRef);

    const uint64_t classNameAddress = memory->putCString(64, "java/lang/String");
    void* localClass = findClass(reinterpret_cast<void*>(static_cast<uintptr_t>(envAddress)),
                                 reinterpret_cast<const char*>(
                                     static_cast<uintptr_t>(classNameAddress)));
    assert(localClass != nullptr);
    void* globalClass = newGlobalRef(
        reinterpret_cast<void*>(static_cast<uintptr_t>(envAddress)), localClass);
    assert(globalClass != nullptr && globalClass != localClass);
    assert(isSameObject(reinterpret_cast<void*>(static_cast<uintptr_t>(envAddress)),
                        localClass, globalClass) == 1u);

    void* duplicateLocal = newLocalRef(
        reinterpret_cast<void*>(static_cast<uintptr_t>(envAddress)), globalClass);
    assert(duplicateLocal != nullptr && duplicateLocal != globalClass);
    assert(isSameObject(reinterpret_cast<void*>(static_cast<uintptr_t>(envAddress)),
                        duplicateLocal, globalClass) == 1u);
    deleteLocalRef(reinterpret_cast<void*>(static_cast<uintptr_t>(envAddress)),
                   duplicateLocal);

    AndroidObjectHandle object = 0;
    assert(execution->allocateObject("Lcom/example/NativeObject;", object));
    uint64_t localObject = 0;
    assert(runtime->makeLocalObjectReference(object, localObject));
    void* globalObject = newGlobalRef(
        reinterpret_cast<void*>(static_cast<uintptr_t>(envAddress)),
        reinterpret_cast<void*>(static_cast<uintptr_t>(localObject)));
    assert(globalObject != nullptr);

    assert(runtime->references()->globalReferenceCount() == 2);
    assert(runtime->detachCurrentThread());

    AndroidObjectHandle resolved = 0;
    assert(!runtime->resolveObjectReference(localObject, resolved));
    assert(runtime->resolveObjectReference(
        static_cast<uint64_t>(reinterpret_cast<uintptr_t>(globalObject)), resolved));
    assert(resolved == object);

    std::string descriptor;
    assert(runtime->references()->resolveClass(
        static_cast<uint64_t>(reinterpret_cast<uintptr_t>(globalClass)), descriptor));
    assert(descriptor == "Ljava/lang/String;");

    uint64_t secondEnv = 0;
    assert(runtime->attachCurrentThread(secondEnv));
    auto* secondEnvObject = reinterpret_cast<void**>(static_cast<uintptr_t>(secondEnv));
    auto** secondTable = static_cast<void**>(*secondEnvObject);
    const auto secondDeleteGlobal = functionAt<DeleteRefFn>(secondTable, 22);
    secondDeleteGlobal(reinterpret_cast<void*>(static_cast<uintptr_t>(secondEnv)), globalObject);
    secondDeleteGlobal(reinterpret_cast<void*>(static_cast<uintptr_t>(secondEnv)), globalClass);
    assert(runtime->references()->globalReferenceCount() == 0);
    assert(runtime->detachCurrentThread());

    std::filesystem::remove(path);
    return 0;
}
