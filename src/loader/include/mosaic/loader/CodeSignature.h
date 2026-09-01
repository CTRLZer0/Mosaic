/*
 * Mosaic — Mach-O code-signature inspection.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: shared embedded-signature parsing plus CodeDirectory verification.
 * Changelog:
 * - 2026-09-01: expose bounded SuperBlob parsing for signing/JIT-intent reuse.
 */
#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/loader/MachOLoader.h>

namespace mosaic::loader {

struct EmbeddedSignatureBlobView {
    uint32_t slot = 0;
    uint32_t magic = 0;
    std::span<const uint8_t> bytes;

    [[nodiscard]] std::span<const uint8_t> payload() const noexcept {
        return bytes.size() < 8 ? std::span<const uint8_t>{} : bytes.subspan(8);
    }
};

/// Parses Apple's embedded-signature SuperBlob with strict bounds validation.
/// Returned spans borrow `signature`; callers must not outlive or mutate it.
/// This is the single structural parser shared by verification, entitlement
/// inspection and future signing diagnostics.
[[nodiscard]] core::Status parseEmbeddedSignatureBlobs(
    std::span<const uint8_t> signature,
    std::vector<EmbeddedSignatureBlobView>& out);

struct CodeDirectoryInfo {
    std::string identifier;
    std::string teamIdentifier;
    std::string cdHash;
    uint32_t version = 0;
    uint32_t flags = 0;
    uint64_t codeLimit = 0;
    uint32_t codeSlotCount = 0;
    uint32_t specialSlotCount = 0;
    uint32_t pageSize = 0;
    uint8_t hashType = 0;
    uint8_t hashSize = 0;
    bool adHoc = false;
    bool codeSlotsValid = false;
};

struct CodeSignatureInfo {
    bool present = false;
    bool codeSlotsValid = false;
    std::vector<CodeDirectoryInfo> codeDirectories;
};

class CodeSignatureVerifier {
public:
    core::Status verify(const std::string& path, const ImageInfo& image,
                        CodeSignatureInfo& out) const;
};

}  // namespace mosaic::loader
