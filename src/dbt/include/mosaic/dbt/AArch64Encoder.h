/*
 * Mosaic — DBT compatibility aliases for the shared AArch64 encoder.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * New code should include <mosaic/codegen/AArch64Encoder.h> directly.
 */
#pragma once

#include <mosaic/codegen/AArch64Encoder.h>

namespace mosaic::dbt {

using AArch64Encoder = codegen::AArch64Encoder;
using codegen::emitMoveImmediate64;

}  // namespace mosaic::dbt
