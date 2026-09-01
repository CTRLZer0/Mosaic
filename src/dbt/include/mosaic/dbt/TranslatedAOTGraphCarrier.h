/*
 * Mosaic — translated dependency-graph Mach-O carrier.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: merges an immutable set of precompiled translated artifacts into one
 * dyld-mapped carrier so every guest image shares one linear guest/host bias.
 */
#pragma once

#include <cstddef>
#include <string>

#include <mosaic/aot/AOTDependencyManifest.h>
#include <mosaic/core/Status.h>
#include <mosaic/dbt/TranslatedAOT.h>
#include <mosaic/dbt/TranslatedMachOCarrier.h>

namespace mosaic::dbt {

struct TranslatedAOTGraphCarrierResult {
    TranslatedMachOCarrierResult carrier;
    TranslatedAOTDescription mergedDescription;
    size_t imageCount = 0;
    size_t bridgeCount = 0;
};

class TranslatedAOTGraphCarrierBuilder {
public:
    /// `stagingDirectory` contains the immutable per-node artifacts referenced
    /// by `manifest.artifactRelativePath`. No translation occurs here.
    core::Status build(const std::string& stagingDirectory,
                       const aot::AOTDependencyManifestData& manifest,
                       const TranslatedMachOCarrierOptions& options,
                       TranslatedAOTGraphCarrierResult& out) const;
};

}  // namespace mosaic::dbt
