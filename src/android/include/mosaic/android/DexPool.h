/*
 * Mosaic — DEX constant-pool access.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: bounds-checked resolution of string_ids and type_ids consumed by
 *         delegated const-string/new-instance operations.
 * AOSP reference: platform/art/libdexfile/dex/dex_file.*.
 * Changelog:
 * - 2026-08-31: initial string/type constant-pool access.
 */
#pragma once

#include <cstdint>
#include <span>
#include <string>

#include <mosaic/core/Status.h>

namespace mosaic::android {

core::Status resolveDexString(std::span<const uint8_t> dex,
                              uint32_t stringIndex,
                              std::string& out);

core::Status resolveDexTypeDescriptor(std::span<const uint8_t> dex,
                                      uint32_t typeIndex,
                                      std::string& out);

}  // namespace mosaic::android
