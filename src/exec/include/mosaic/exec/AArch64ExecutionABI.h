/*
 * Mosaic — reusable AArch64 translated-execution register ABI.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: one host-register contract shared by code generators and execution
 * thunks. Keep guest state and Mosaic-private scratch registers disjoint.
 */
#pragma once

#include <cstdint>

namespace mosaic::exec {

constexpr uint8_t kAArch64GuestGPRCount = 16;
constexpr uint8_t kAArch64DynamicTargetRegister = 16;
constexpr uint8_t kAArch64AddressScratchRegister = 17;

// x18 is intentionally untouched on Apple platforms: it is platform-reserved.
constexpr uint8_t kAArch64InvokerFrameRegister = 26;
constexpr uint8_t kAArch64InvokerCodeRegister = 27;
constexpr uint8_t kAArch64GuestAddressBiasRegister = 28;

}  // namespace mosaic::exec
