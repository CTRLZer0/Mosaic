/*
 * Mosaic — Darwin translated bridge ABI catalog.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Maps known Darwin external symbols to an ISA-neutral value-class contract.
 * Guest-specific executors remain responsible for mapping these classes to
 * their architecture's registers and stack layout.
 */
#pragma once

#include <string_view>

#include <mosaic/exec/TranslatedBridgeABI.h>

namespace mosaic::exec {

TranslatedBridgeABI darwinBridgeABIForSymbol(std::string_view symbolName);

}  // namespace mosaic::exec
