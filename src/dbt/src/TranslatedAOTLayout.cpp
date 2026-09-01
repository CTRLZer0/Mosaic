/*
 * Mosaic — translated AOT binary-layout invariants.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/dbt/TranslatedAOT.h>

#include <type_traits>

namespace mosaic::dbt {

static_assert(std::is_standard_layout_v<TranslatedAOTHeader>);
static_assert(std::is_standard_layout_v<TranslatedAOTBlockDescriptor>);
static_assert(sizeof(TranslatedAOTHeader) == 96,
              "translated AOT header layout changed; bump the format before shipping");
static_assert(sizeof(TranslatedAOTBlockDescriptor) == 40,
              "translated AOT block layout changed; bump the format before shipping");

}  // namespace mosaic::dbt
