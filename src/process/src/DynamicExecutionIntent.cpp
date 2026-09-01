/*
 * Mosaic — guest dynamic-execution intent
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: derives dynamic-execution/JIT intent from an original guest Mach-O.
 * Structural embedded-signature parsing is owned by mosaic::loader; this module
 * only locates LC_CODE_SIGNATURE and interprets entitlement semantics.
 * Changelog:
 * - 2026-09-01: reuse the core overflow-safe range contract used by the loader.
 */
#include <mosaic/process/DynamicExecutionIntent.h>

#include <mosaic/core/CheckedArithmetic.h>
#include <mosaic/loader/CodeSignature.h>

#include <CoreFoundation/CoreFoundation.h>
#include <mach-o/loader.h>

#include <cstddef>
#include <cstring>
#include <limits>
#include <memory>
#include <type_traits>
#include <vector>

namespace mosaic::process {
namespace {

constexpr uint32_t kXMLCodeSignatureEntitlementsMagic = 0xfade7171U;
constexpr uint32_t kDERCodeSignatureEntitlementsMagic = 0xfade7172U;
constexpr uint32_t kXMLCodeSignatureEntitlementsSlot = 5U;
constexpr uint32_t kDERCodeSignatureEntitlementsSlot = 7U;

template <typename T>
struct CFReleaser {
    void operator()(T value) const {
        if (value != nullptr) CFRelease(value);
    }
};

template <typename T>
using CFPointer = std::unique_ptr<std::remove_pointer_t<T>, CFReleaser<T>>;

[[nodiscard]] bool entitlementBoolean(CFDictionaryRef dictionary, CFStringRef key) noexcept {
    if (dictionary == nullptr || key == nullptr) return false;
    const CFTypeRef value = CFDictionaryGetValue(dictionary, key);
    if (value == nullptr || CFGetTypeID(value) != CFBooleanGetTypeID()) return false;
    return CFBooleanGetValue(static_cast<CFBooleanRef>(value));
}

[[nodiscard]] bool entitlementPresent(CFDictionaryRef dictionary, CFStringRef key) noexcept {
    return dictionary != nullptr && key != nullptr && CFDictionaryContainsKey(dictionary, key);
}

[[nodiscard]] core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

[[nodiscard]] core::Status parseXMLEntitlements(std::span<const uint8_t> payload,
                                                DynamicExecutionIntent& intent) {
    if (payload.empty() || payload.size() > static_cast<size_t>(std::numeric_limits<CFIndex>::max()))
        return invalid("invalid XML entitlement payload length");

    CFPointer<CFDataRef> data(CFDataCreate(
        kCFAllocatorDefault, payload.data(), static_cast<CFIndex>(payload.size())));
    if (!data) return invalid("unable to allocate XML entitlement property-list data");

    CFErrorRef rawError = nullptr;
    CFPointer<CFPropertyListRef> propertyList(CFPropertyListCreateWithData(
        kCFAllocatorDefault, data.get(), kCFPropertyListImmutable, nullptr, &rawError));
    CFPointer<CFErrorRef> error(rawError);
    if (!propertyList || CFGetTypeID(propertyList.get()) != CFDictionaryGetTypeID())
        return invalid("embedded XML entitlements are not a property-list dictionary");

    const auto dictionary = static_cast<CFDictionaryRef>(propertyList.get());
    intent.hasXMLCodeSignatureEntitlements = true;
    intent.allowJIT = entitlementBoolean(dictionary, CFSTR("com.apple.security.cs.allow-jit"));
    intent.jitWriteAllowlist = entitlementBoolean(
        dictionary, CFSTR("com.apple.security.cs.jit-write-allowlist"));
    intent.allowUnsignedExecutableMemory = entitlementBoolean(
        dictionary, CFSTR("com.apple.security.cs.allow-unsigned-executable-memory"));
    intent.disableExecutablePageProtection = entitlementBoolean(
        dictionary, CFSTR("com.apple.security.cs.disable-executable-page-protection"));
    intent.extendedVirtualAddressing = entitlementBoolean(
        dictionary, CFSTR("com.apple.developer.kernel.extended-virtual-addressing"));
    intent.increasedMemoryLimit = entitlementBoolean(
        dictionary, CFSTR("com.apple.developer.kernel.increased-memory-limit"));
    intent.webBrowserEngineHost = entitlementBoolean(
        dictionary, CFSTR("com.apple.developer.web-browser-engine.host"));
    intent.webBrowserEngineWebContent = entitlementBoolean(
        dictionary, CFSTR("com.apple.developer.web-browser-engine.webcontent"));
    intent.webBrowserEngineRendering = entitlementBoolean(
        dictionary, CFSTR("com.apple.developer.web-browser-engine.rendering"));
    intent.embeddedWebBrowserEngine = entitlementBoolean(
        dictionary, CFSTR("com.apple.developer.embedded-web-browser-engine"));

    // Presence is useful metadata even when the association value is an array,
    // but it does not independently imply JIT support.
    if (entitlementPresent(
            dictionary, CFSTR("com.apple.developer.embedded-web-browser-engine.engine-association"))) {
        intent.embeddedWebBrowserEngine = true;
    }
    return core::Status::ok();
}

}  // namespace

core::Status inspectDynamicExecutionIntent(std::span<const uint8_t> machO,
                                           DynamicExecutionIntent& out) {
    out = {};
    if (machO.size() < sizeof(mach_header_64)) return invalid("Mach-O header is truncated");

    mach_header_64 header{};
    std::memcpy(&header, machO.data(), sizeof(header));
    if (header.magic != MH_MAGIC_64)
        return invalid("dynamic execution intent requires a thin MH_MAGIC_64 image");
    if (header.sizeofcmds > machO.size() - sizeof(header))
        return invalid("Mach-O load-command table is truncated");

    size_t cursor = sizeof(header);
    const size_t commandsEnd = cursor + header.sizeofcmds;
    uint32_t signatureOffset = 0;
    uint32_t signatureSize = 0;

    for (uint32_t index = 0; index < header.ncmds; ++index) {
        if (!core::rangeFits(cursor, sizeof(load_command), commandsEnd))
            return invalid("Mach-O load command is truncated");
        load_command command{};
        std::memcpy(&command, machO.data() + cursor, sizeof(command));
        if (command.cmdsize < sizeof(load_command) ||
            !core::rangeFits(cursor, command.cmdsize, commandsEnd)) {
            return invalid("Mach-O load command has an invalid size");
        }

        if (command.cmd == LC_CODE_SIGNATURE) {
            if (command.cmdsize < sizeof(linkedit_data_command))
                return invalid("LC_CODE_SIGNATURE is truncated");
            linkedit_data_command signature{};
            std::memcpy(&signature, machO.data() + cursor, sizeof(signature));
            signatureOffset = signature.dataoff;
            signatureSize = signature.datasize;
        }
        cursor += command.cmdsize;
    }

    if (signatureSize == 0) return core::Status::ok();
    if (!core::rangeFits(signatureOffset, signatureSize, machO.size()))
        return invalid("LC_CODE_SIGNATURE points outside the Mach-O image");

    std::vector<loader::EmbeddedSignatureBlobView> blobs;
    auto status = loader::parseEmbeddedSignatureBlobs(
        machO.subspan(signatureOffset, signatureSize), blobs);
    if (!status) return status;

    for (const auto& blob : blobs) {
        if (blob.slot == kDERCodeSignatureEntitlementsSlot ||
            blob.magic == kDERCodeSignatureEntitlementsMagic) {
            out.hasDERCodeSignatureEntitlements = true;
        }

        if (blob.slot != kXMLCodeSignatureEntitlementsSlot &&
            blob.magic != kXMLCodeSignatureEntitlementsMagic) {
            continue;
        }
        if (blob.magic != kXMLCodeSignatureEntitlementsMagic)
            return invalid("XML entitlement slot has an unexpected blob magic");

        status = parseXMLEntitlements(blob.payload(), out);
        if (!status) return status;
    }

    return core::Status::ok();
}

}  // namespace mosaic::process
