/*
 * Mosaic — XEC execution backend identity
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: backend-neutral identities shared by the scheduler and execution
 * backends. Code strategy is intentionally orthogonal to submission transport.
 */
#pragma once

#include <cstdint>

namespace mosaic::exec {

enum class XECBackendVariant : uint8_t {
    CPU = 0,
    MetalHot,
    MetalDataflow,
    MetalStitched,
};

enum class XECSubmissionBackend : uint8_t {
    CPU = 0,
    ClassicMetal,
    Metal4,
};

[[nodiscard]] constexpr bool xecIsMetalVariant(
    XECBackendVariant variant) noexcept {
    return variant != XECBackendVariant::CPU;
}

[[nodiscard]] constexpr bool xecIsMetalSubmissionBackend(
    XECSubmissionBackend backend) noexcept {
    return backend == XECSubmissionBackend::ClassicMetal ||
           backend == XECSubmissionBackend::Metal4;
}

}  // namespace mosaic::exec
