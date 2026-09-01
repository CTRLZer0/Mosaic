/*
 * Mosaic — bundle-local translated dependency-graph preparation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: publishes one immutable unsigned graph carrier through Mosaic's
 * shared AOT cache lifecycle. Per-image compiler staging remains unpublished.
 */
#pragma once

#include <cstdint>
#include <string>

#include <mosaic/core/Status.h>
#include <mosaic/dbt/X86AOTDependencyCompiler.h>

namespace mosaic::dbt {

constexpr uint32_t kTranslatedAOTGraphCacheVersion = 2U;

struct TranslatedAOTGraphPreparationResult {
    std::string carrierPath;
    bool generated = false;
    X86AOTDependencyCompileReport compileReport;
};

class TranslatedAOTGraphPreparationService {
public:
    core::Status ensureForBundle(
        const std::string& bundlePath,
        TranslatedAOTGraphPreparationResult& result) const;
};

}  // namespace mosaic::dbt
