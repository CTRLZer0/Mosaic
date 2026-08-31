/*
 * Mosaic — guest dynamic-execution intent contracts
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/process/DynamicExecutionIntent.h>

#include <mach-o/loader.h>

#include <cassert>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <vector>

using namespace mosaic::process;

namespace {

void appendBE32(std::vector<uint8_t>& bytes, uint32_t value) {
    bytes.push_back(static_cast<uint8_t>((value >> 24U) & 0xffU));
    bytes.push_back(static_cast<uint8_t>((value >> 16U) & 0xffU));
    bytes.push_back(static_cast<uint8_t>((value >> 8U) & 0xffU));
    bytes.push_back(static_cast<uint8_t>(value & 0xffU));
}

std::vector<uint8_t> makeMachO(std::string_view xml) {
    constexpr uint32_t superBlobMagic = 0xfade0cc0U;
    constexpr uint32_t entitlementMagic = 0xfade7171U;
    constexpr uint32_t entitlementSlot = 5U;

    const size_t signatureOffset = sizeof(mach_header_64) + sizeof(linkedit_data_command);
    const size_t entitlementBlobLength = 8 + xml.size();
    const size_t signatureLength = 12 + 8 + entitlementBlobLength;

    mach_header_64 header{};
    header.magic = MH_MAGIC_64;
    header.cputype = CPU_TYPE_ARM64;
    header.cpusubtype = CPU_SUBTYPE_ARM64_ALL;
    header.filetype = MH_EXECUTE;
    header.ncmds = 1;
    header.sizeofcmds = sizeof(linkedit_data_command);

    linkedit_data_command signature{};
    signature.cmd = LC_CODE_SIGNATURE;
    signature.cmdsize = sizeof(signature);
    signature.dataoff = static_cast<uint32_t>(signatureOffset);
    signature.datasize = static_cast<uint32_t>(signatureLength);

    std::vector<uint8_t> image(signatureOffset);
    std::memcpy(image.data(), &header, sizeof(header));
    std::memcpy(image.data() + sizeof(header), &signature, sizeof(signature));

    appendBE32(image, superBlobMagic);
    appendBE32(image, static_cast<uint32_t>(signatureLength));
    appendBE32(image, 1);
    appendBE32(image, entitlementSlot);
    appendBE32(image, 20);
    appendBE32(image, entitlementMagic);
    appendBE32(image, static_cast<uint32_t>(entitlementBlobLength));
    image.insert(image.end(), xml.begin(), xml.end());
    return image;
}

}  // namespace

int main() {
    constexpr std::string_view xml = R"PLIST(<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>com.apple.security.cs.allow-jit</key><true/>
<key>com.apple.security.cs.jit-write-allowlist</key><true/>
<key>com.apple.developer.kernel.extended-virtual-addressing</key><true/>
<key>com.apple.developer.kernel.increased-memory-limit</key><true/>
<key>com.apple.developer.web-browser-engine.webcontent</key><true/>
</dict></plist>)PLIST";

    auto image = makeMachO(xml);
    DynamicExecutionIntent intent;
    auto status = inspectDynamicExecutionIntent(image, intent);
    assert(status);
    assert(intent.hasXMLCodeSignatureEntitlements);
    assert(intent.allowJIT);
    assert(intent.jitWriteAllowlist);
    assert(intent.extendedVirtualAddressing);
    assert(intent.increasedMemoryLimit);
    assert(intent.webBrowserEngineWebContent);
    assert(intent.requestsDynamicCode());
    assert(intent.benefitsFromXEC());

    // A valid unsigned thin image is not an error; it simply has no execution
    // intent to preflight.
    mach_header_64 unsignedHeader{};
    unsignedHeader.magic = MH_MAGIC_64;
    unsignedHeader.cputype = CPU_TYPE_ARM64;
    unsignedHeader.cpusubtype = CPU_SUBTYPE_ARM64_ALL;
    unsignedHeader.filetype = MH_EXECUTE;
    std::vector<uint8_t> unsignedImage(sizeof(unsignedHeader));
    std::memcpy(unsignedImage.data(), &unsignedHeader, sizeof(unsignedHeader));
    status = inspectDynamicExecutionIntent(unsignedImage, intent);
    assert(status);
    assert(!intent.benefitsFromXEC());

    // Corrupt signature bounds are rejected before any property-list parsing.
    auto corrupt = image;
    auto* command = reinterpret_cast<linkedit_data_command*>(
        corrupt.data() + sizeof(mach_header_64));
    command->dataoff = 0xfffffff0U;
    status = inspectDynamicExecutionIntent(corrupt, intent);
    assert(!status);

    return 0;
}
