/*
 * Mosaic — bundle-local translated AOT preparation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: reuses Mosaic's canonical AOT source-stamp/metadata cache contract
 * for x86-64 translated artifacts.
 */
#pragma once

#include <string>

#include <mosaic/core/Status.h>
#include <mosaic/dbt/X86AOTCompiler.h>

namespace mosaic::dbt {

// Bump whenever the translator semantics or executable carrier contract change
// without requiring an on-disk TranslatedAOT layout version bump.
constexpr uint32_t kTranslatedAOTCacheVersion = 3;

struct TranslatedAOTPreparationResult {
    std::string imagePath;
    bool generated = false;
    X86AOTCompileReport compileReport;
};

class TranslatedAOTPreparationService {
public:
    core::Status ensureForBundle(const std::string& bundlePath,
                                 TranslatedAOTPreparationResult& result) const;
};

}  // namespace mosaic::dbt
