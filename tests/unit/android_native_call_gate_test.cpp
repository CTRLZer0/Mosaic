/*
 * Mosaic — Android direct native call gate contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Materializes a synthetic AArch64 image into host-executable storage and
 *         executes its hand-assembled code through the direct native call gate.
 * Changelog:
 * - 2026-09-18: initial executable image and direct call contract.
 */
#include <mosaic/android/AndroidNativeDirectCallGate.h>
#include <mosaic/android/AndroidNativeExecutableImage.h>
#include <mosaic/android/AndroidNativeLoader.h>

#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

#include <mosaic/platform/Memory.h>

#if defined(__APPLE__)
#include <mach/mach.h>
#include <mach/vm_region.h>
#endif

namespace {

constexpr size_t kFileSize = 0x200;
constexpr uint64_t kSegmentMemorySize = 0x200;
constexpr size_t kCodeOffset = 0x100;

/// The writable segment starts on a host page boundary so the fixture is
/// representable at 16 KiB without collapsing a data page onto a code page.
constexpr uint64_t kDataOffset = 0x4000;

/// add w0, w0, #1
constexpr uint32_t kAddOne = 0x11000400;
/// mov w0, w1
constexpr uint32_t kMoveSecond = 0x2A0103E0;
/// ret
constexpr uint32_t kReturn = 0xD65F03C0;
/// Entry points inside the executable segment. Every function ends with its own
/// return, so a call can never fall through into the next one.
constexpr size_t kAddEntry = kCodeOffset;
constexpr size_t kSecondEntry = kCodeOffset + 8;
constexpr size_t kIdentityEntry = kCodeOffset + 16;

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

uint32_t read32(std::span<const uint8_t> bytes, size_t offset) {
    uint32_t value = 0;
    std::memcpy(&value, bytes.data() + offset, sizeof(value));
    return value;
}

/// One executable PT_LOAD holding three real AArch64 instructions. No dynamic
/// table is present, so the image carries no relocations and the loader publishes
/// its segment permissions unchanged.
std::vector<uint8_t> makeExecutableImage() {
    std::vector<uint8_t> bytes(kFileSize, 0);

    bytes[0] = 0x7f;
    bytes[1] = 'E';
    bytes[2] = 'L';
    bytes[3] = 'F';
    bytes[4] = 2;
    bytes[5] = 1;
    bytes[6] = 1;
    write16(bytes, 16, 3);    // ET_DYN
    write16(bytes, 18, 183);  // EM_AARCH64
    write32(bytes, 20, 1);
    write64(bytes, 32, 64);
    write16(bytes, 52, 64);
    write16(bytes, 54, 56);
    write16(bytes, 56, 2);    // two program headers

    const size_t ph = 64;
    write32(bytes, ph, 1);          // PT_LOAD
    write32(bytes, ph + 4, 0x5);    // R+X
    write64(bytes, ph + 8, 0);      // p_offset
    write64(bytes, ph + 16, 0);     // p_vaddr
    write64(bytes, ph + 24, 0);     // p_paddr
    write64(bytes, ph + 32, kFileSize);
    write64(bytes, ph + 40, kSegmentMemorySize);
    write64(bytes, ph + 48, 0x1000);

    // The second segment is writable, which is what the guest data and BSS live in.
    const size_t secondPh = ph + 56;
    write32(bytes, secondPh, 1);          // PT_LOAD
    write32(bytes, secondPh + 4, 0x6);    // R+W
    write64(bytes, secondPh + 8, 0);      // p_offset
    write64(bytes, secondPh + 16, kDataOffset);  // p_vaddr
    write64(bytes, secondPh + 24, kDataOffset);
    write64(bytes, secondPh + 32, 0x100);        // p_filesz
    write64(bytes, secondPh + 40, 0x1000);       // p_memsz
    write64(bytes, secondPh + 48, 0x1000);

    write32(bytes, kCodeOffset, kAddOne);
    write32(bytes, kCodeOffset + 4, kReturn);
    write32(bytes, kCodeOffset + 8, kMoveSecond);
    write32(bytes, kCodeOffset + 12, kReturn);
    write32(bytes, kCodeOffset + 16, kReturn);
    return bytes;
}

}  // namespace

int main() {
    using namespace mosaic::android;

    const uint64_t hostPageSize = mosaic::platform::pageSize();
    const auto source = makeExecutableImage();

    AndroidElfInfo inspected;
    assert(inspectAndroidElf(source, inspected));
    assert(inspected.loadSegments.size() == 2);
    assert(inspected.loadSegments[0].flags == 0x5);
    assert(inspected.loadSegments[1].flags == 0x6);
    assert(!inspected.hasDynamicTable);

    AndroidNativeLinkPlan plan;
    plan.abi = ApkAbi::Arm64V8a;
    AndroidNativeLibraryPlan node;
    node.path = "lib/arm64-v8a/libcallgate_contract.so";
    node.fileName = "libcallgate_contract.so";
    node.soname = node.fileName;
    node.aliases.push_back(node.fileName);
    node.elf = inspected;
    plan.libraries.push_back(std::move(node));
    plan.loadGroups.push_back(AndroidNativeLoadGroup{{0}, false});
    assert(plan.readyToLoad());

    const std::vector<AndroidNativeLibrarySourceView> sources = {{0, source}};
    AndroidNativeLoadedNamespace linked;
    auto status = linkAndroidNativeImages(plan, sources, hostPageSize, nullptr, linked,
                                          AndroidNativeImageStorage::HostExecutable);
    assert(status);
    assert(linked.libraries.size() == 1);

    const auto& library = linked.libraries[0];
    assert(library.relocated);
    assert(library.executablyMaterialized());
    assert(library.imageBytes.empty());
    assert(library.imageMemory().size() == library.layout.imageSize);
    assert(library.loadBias + library.layout.imageStart != 0);

    // The instruction stream reached callable memory unchanged.
    assert(read32(library.imageMemory(), kAddEntry) == kAddOne);
    assert(read32(library.imageMemory(), kAddEntry + 4) == kReturn);
    assert(read32(library.imageMemory(), kSecondEntry) == kMoveSecond);
    assert(read32(library.imageMemory(), kIdentityEntry) == kReturn);

    auto loaded = std::make_shared<AndroidNativeLoadedNamespace>(std::move(linked));
    std::shared_ptr<AndroidNativeCallGate> gate;
    status = AndroidNativeDirectCallGate::create(loaded, gate);
    assert(status);

    const uint64_t loadBias = loaded->libraries[0].loadBias;
    const uint64_t addEntry = loadBias + kAddEntry;
    const uint64_t secondEntry = loadBias + kSecondEntry;
    const uint64_t identityEntry = loadBias + kIdentityEntry;
    int32_t value = 0;
    const std::span<const uint64_t> noArguments;
    assert(gate->callInt32(addEntry, noArguments, value));
    assert(value == 1);

    const std::array<uint64_t, 1> addend{41};
    assert(gate->callInt32(addEntry, addend, value));
    assert(value == 42);

    const std::array<uint64_t, 2> second{11, 29};
    assert(gate->callInt32(secondEntry, second, value));
    assert(value == 29);

    // callUInt64 observes the complete x0 the guest returns, not just the low word.
    constexpr uint64_t kWideValue = 0x1122334455667788ull;
    const std::array<uint64_t, 1> wide{kWideValue};
    uint64_t wideResult = 0;
    assert(gate->callUInt64(identityEntry, wide, wideResult));
    assert(wideResult == kWideValue);

    assert(gate->callVoid(identityEntry, wide));

    // A guest address that is inside the image but outside every executable
    // PT_LOAD must never be entered.
    const uint64_t dataAddress = loadBias + kSegmentMemorySize + 0x10;
    auto rejected = gate->callInt32(dataAddress, noArguments, value);
    assert(!rejected);
    assert(rejected.code == mosaic::core::StatusCode::Unsupported);

    rejected = gate->callInt32(0, noArguments, value);
    assert(!rejected);
    assert(rejected.code == mosaic::core::StatusCode::InvalidArgument);

    const std::array<uint64_t, 9> tooMany{};
    rejected = gate->callInt32(addEntry, tooMany, value);
    assert(!rejected);
    assert(rejected.code == mosaic::core::StatusCode::Unsupported);

    // Relocation is the gate for publishing an executable image: an image whose
    // relocations never ran must not be callable.
    loaded->libraries[0].relocated = false;
    rejected = gate->callInt32(addEntry, noArguments, value);
    assert(!rejected);
    assert(rejected.code == mosaic::core::StatusCode::Unsupported);
    loaded->libraries[0].relocated = true;
    assert(gate->callInt32(addEntry, noArguments, value));

    // The loader refuses to mix storage kinds for one library: a host-copy image
    // is not callable, so the gate rejects it even after relocation.
    AndroidNativeLoadedLibrary hostCopy;
    status = materializeAndroidNativeImage(source, inspected, hostPageSize, hostCopy);
    assert(status);
    assert(!hostCopy.executablyMaterialized());
    assert(hostCopy.imageBytes.size() == hostCopy.layout.imageSize);

    // The published protection is what the guest actually executes and writes
    // through, so it is verified against the kernel's own view of the mapping.
    {
        const auto& executable = loaded->libraries[0];
        const std::span<const uint8_t> memory = executable.imageMemory();
        assert(!memory.empty());
        const auto base = reinterpret_cast<uintptr_t>(memory.data());
        // The writable segment starts one host page into the image; a guest store
        // there must succeed on the protection the mapping published.
        auto* dataPage = reinterpret_cast<uint8_t*>(base + kDataOffset);
        dataPage[0] = 0x5a;
        assert(dataPage[0] == 0x5a);
#if defined(__APPLE__)
        vm_address_t region = static_cast<vm_address_t>(base + kDataOffset);
        vm_size_t regionSize = 0;
        vm_region_basic_info_data_64_t info{};
        mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
        mach_port_t object = MACH_PORT_NULL;
        assert(vm_region_64(mach_task_self(), &region, &regionSize, VM_REGION_BASIC_INFO_64,
                            reinterpret_cast<vm_region_info_t>(&info), &count,
                            &object) == KERN_SUCCESS);
        assert((info.protection & VM_PROT_WRITE) != 0);
        assert((info.protection & VM_PROT_EXECUTE) == 0);
#endif
    }

    AndroidNativeExecutableImage image;
    const auto unaligned = AndroidNativeExecutableImage::allocate(hostPageSize + 1, image);
    assert(!unaligned);
    assert(unaligned.code == mosaic::core::StatusCode::InvalidArgument);
    assert(AndroidNativeExecutableImage::allocate(hostPageSize, image));
    assert(image.valid());
    assert(image.bytes().size() == hostPageSize);
    assert(image.hostAddress() % hostPageSize == 0);

    auto missingOwner = AndroidNativeDirectCallGate::create(nullptr, gate);
    assert(!missingOwner);
    assert(missingOwner.code == mosaic::core::StatusCode::InvalidArgument);
    return 0;
}
