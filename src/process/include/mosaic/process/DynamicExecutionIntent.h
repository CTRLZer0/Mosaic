/*
 * Mosaic — guest dynamic-execution intent
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: extracts dynamic-code and high-memory intent from the original guest
 * Mach-O signature before Mosaic re-signs/stages it. These values are metadata;
 * Mosaic never grants an entitlement that its runner does not possess.
 * Changelog:
 * - 2026-09-01: initial code-signature entitlement intent model for XEC.
 */
#pragma once

#include <cstdint>
#include <span>

#include <mosaic/core/Status.h>

namespace mosaic::process {

struct DynamicExecutionIntent {
    bool hasXMLCodeSignatureEntitlements = false;
    bool hasDERCodeSignatureEntitlements = false;

    bool allowJIT = false;
    bool jitWriteAllowlist = false;
    bool allowUnsignedExecutableMemory = false;
    bool disableExecutablePageProtection = false;

    bool extendedVirtualAddressing = false;
    bool increasedMemoryLimit = false;

    bool webBrowserEngineHost = false;
    bool webBrowserEngineWebContent = false;
    bool webBrowserEngineRendering = false;
    bool embeddedWebBrowserEngine = false;

    [[nodiscard]] bool requestsDynamicCode() const noexcept {
        return allowJIT || jitWriteAllowlist || allowUnsignedExecutableMemory ||
               disableExecutablePageProtection || webBrowserEngineWebContent;
    }

    [[nodiscard]] bool benefitsFromXEC() const noexcept {
        return requestsDynamicCode() || webBrowserEngineHost ||
               webBrowserEngineRendering || embeddedWebBrowserEngine ||
               extendedVirtualAddressing || increasedMemoryLimit;
    }
};

/// Inspects one thin MH_MAGIC_64 image. A valid image without embedded
/// entitlements returns success with an empty intent. The original entitlement
/// dictionary is read only as compatibility metadata and is never propagated to
/// the runner by this API.
[[nodiscard]] core::Status inspectDynamicExecutionIntent(
    std::span<const uint8_t> machO,
    DynamicExecutionIntent& out);

}  // namespace mosaic::process
