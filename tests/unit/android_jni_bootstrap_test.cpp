/*
 * Mosaic — Android JNI bootstrap contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Library-local JNI_OnLoad discovery, call-gate and version contracts.
 * Changelog:
 * - 2026-09-01: initial JNI_OnLoad bootstrap coverage.
 */
#include <mosaic/android/AndroidJniBootstrap.h>

#include <cassert>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace {

constexpr uint64_t kBase = 0x10000;
constexpr size_t kDynamicOffset = 0x200;
constexpr size_t kSymbolOffset = 0x300;
constexpr size_t kStringOffset = 0x400;
constexpr size_t kHashOffset = 0x500;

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

struct SyntheticImage {
    std::vector<uint8_t> bytes;
    mosaic::android::AndroidElfInfo elf;
};

SyntheticImage makeImage(std::string_view exportedName) {
    SyntheticImage image;
    image.bytes.resize(0x1000, 0);
    image.bytes[0] = 0x7f;
    image.bytes[1] = 'E';
    image.bytes[2] = 'L';
    image.bytes[3] = 'F';
    write64(image.bytes, 32, 64);
    write16(image.bytes, 54, 56);
    write16(image.bytes, 56, 2);

    write32(image.bytes, 64, 1);
    write32(image.bytes, 68, 0x5);  // R-X
    write64(image.bytes, 72, 0);
    write64(image.bytes, 80, kBase);
    write64(image.bytes, 96, image.bytes.size());
    write64(image.bytes, 104, image.bytes.size());
    write64(image.bytes, 112, 0x1000);

    constexpr size_t dynamicPh = 64 + 56;
    write32(image.bytes, dynamicPh, 2);
    write64(image.bytes, dynamicPh + 8, kDynamicOffset);
    write64(image.bytes, dynamicPh + 16, kBase + kDynamicOffset);
    write64(image.bytes, dynamicPh + 32, 32);
    write64(image.bytes, dynamicPh + 40, 32);
    write64(image.bytes, dynamicPh + 48, 8);
    write64(image.bytes, kDynamicOffset, 4);  // DT_HASH
    write64(image.bytes, kDynamicOffset + 8, kBase + kHashOffset);

    image.bytes[kStringOffset] = 0;
    for (size_t index = 0; index < exportedName.size(); ++index) {
        image.bytes[kStringOffset + 1 + index] = static_cast<uint8_t>(exportedName[index]);
    }
    image.bytes[kStringOffset + 1 + exportedName.size()] = 0;

    const size_t symbol = kSymbolOffset + 24;
    write32(image.bytes, symbol, 1);
    image.bytes[symbol + 4] = static_cast<uint8_t>((1u << 4u) | 2u);  // GLOBAL FUNC
    write16(image.bytes, symbol + 6, 1);
    write64(image.bytes, symbol + 8, kBase + 0x700);
    write64(image.bytes, symbol + 16, 8);

    write32(image.bytes, kHashOffset, 1);
    write32(image.bytes, kHashOffset + 4, 2);
    write32(image.bytes, kHashOffset + 8, 1);
    write32(image.bytes, kHashOffset + 12, 0);
    write32(image.bytes, kHashOffset + 16, 0);

    image.elf.hasDynamicTable = true;
    image.elf.loadSegments.push_back(mosaic::android::AndroidElfLoadSegment{
        0, image.bytes.size(), kBase, image.bytes.size(), 0x1000, 0x5,
    });
    image.elf.dynamic.hasSymbolTable = true;
    image.elf.dynamic.symbolTableVirtualAddress = kBase + kSymbolOffset;
    image.elf.dynamic.symbolEntrySize = 24;
    image.elf.dynamic.hasStringTable = true;
    image.elf.dynamic.stringTableVirtualAddress = kBase + kStringOffset;
    image.elf.dynamic.stringTableSize = 128;
    return image;
}

class RecordingCallGate final : public mosaic::android::AndroidNativeCallGate {
public:
    mosaic::core::Status callInt32(uint64_t functionAddress,
                                   std::span<const uint64_t> arguments,
                                   int32_t& result) override {
        ++calls;
        function = functionAddress;
        assert(arguments.size() == 2);
        vm = arguments[0];
        reserved = arguments[1];
        result = returnedVersion;
        return mosaic::core::Status::ok();
    }

    size_t calls = 0;
    uint64_t function = 0;
    uint64_t vm = 0;
    uint64_t reserved = 1;
    int32_t returnedVersion = mosaic::android::kAndroidJniVersion16;
};

}  // namespace

int main() {
    using namespace mosaic::android;

    auto consumer = makeImage("not_JNI_OnLoad");
    auto native = makeImage("JNI_OnLoad");

    AndroidNativeLinkPlan plan;
    plan.abi = ApkAbi::Arm64V8a;
    plan.libraries.resize(2);
    plan.libraries[0].soname = "libconsumer.so";
    plan.libraries[0].elf = consumer.elf;
    plan.libraries[0].dependencies.push_back(AndroidNativeDependency{
        "libnative.so", AndroidNativeDependencyKind::Packaged, 1,
    });
    plan.libraries[1].soname = "libnative.so";
    plan.libraries[1].elf = native.elf;

    const std::vector<AndroidNativeLibraryImageView> images = {
        {0, consumer.bytes, 0x10000000},
        {1, native.bytes, 0x20000000},
    };
    RecordingCallGate gate;
    AndroidJniOnLoadResult result;

    // JNI_OnLoad must not be inherited from a DT_NEEDED dependency.
    assert(invokeAndroidJniOnLoad(plan, images, 0, 0xabc000, gate, result));
    assert(!result.present);
    assert(!result.invoked);
    assert(gate.calls == 0);

    assert(invokeAndroidJniOnLoad(plan, images, 1, 0xabc000, gate, result));
    assert(result.present);
    assert(result.invoked);
    assert(result.jniVersion == kAndroidJniVersion16);
    assert(result.functionAddress == 0x20000000 + kBase + 0x700);
    assert(gate.calls == 1);
    assert(gate.function == result.functionAddress);
    assert(gate.vm == 0xabc000);
    assert(gate.reserved == 0);

    gate.returnedVersion = 0x00010008;
    const auto badVersion = invokeAndroidJniOnLoad(plan, images, 1, 0xabc000, gate, result);
    assert(!badVersion);
    assert(badVersion.code == mosaic::core::StatusCode::Unsupported);
    assert(result.present && result.invoked);
    assert(result.jniVersion == 0x00010008);

    const auto nullVm = invokeAndroidJniOnLoad(plan, images, 1, 0, gate, result);
    assert(!nullVm);
    assert(nullVm.code == mosaic::core::StatusCode::InvalidFormat);
    assert(isSupportedAndroidJniVersion(kAndroidJniVersion11));
    assert(isSupportedAndroidJniVersion(kAndroidJniVersion16));
    assert(!isSupportedAndroidJniVersion(0x00010008));
    return 0;
}
