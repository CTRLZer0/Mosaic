/*
 * Mosaic — Darwin x86-64 translated bridge ABI catalog.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: producer-side classification of external Darwin symbols into the
 * generic translated bridge ABI contract. Unknown symbols remain explicitly
 * unspecified and therefore cannot be invoked by the executor by accident.
 */
#pragma once

#include <string_view>

#include <mosaic/dbt/TranslatedBridgeABI.h>

namespace mosaic::dbt {

TranslatedBridgeABI darwinX86BridgeABIForSymbol(std::string_view symbolName);

}  // namespace mosaic::dbt
