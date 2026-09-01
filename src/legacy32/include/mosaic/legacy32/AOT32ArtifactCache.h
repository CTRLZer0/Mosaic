/*
 * Mosaic — deterministic Legacy32 AOT artifact cache.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic AOT32 work. Cache identity is intentionally independent of
 * runtime execution so stale artifacts are rejected before a runner starts.
 */
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include <mosaic/core/Status.h>
#include <mosaic/legacy32/AOT32Image.h>

namespace mosaic::legacy32 {

struct AOT32CacheIdentity {
    // Lower/upper-case SHA-256 hex is accepted and normalized to lowercase.
    std::string sourceSHA256;
    uint64_t sliceOffset = 0;
    uint64_t sliceSize = 0;
    uint32_t compilerVersion = 1;
    uint32_t executionABIVersion = 0;
    std::string compatibilityProfile;
};

struct AOT32ArtifactManifest {
    AOT32CacheIdentity identity;
    uint64_t blockCount = 0;
    uint64_t codeSize = 0;
    uint64_t seedCount = 0;
    uint64_t unsupportedInstructionCount = 0;
};

class AOT32ArtifactCache {
public:
    // Stable filesystem-safe key derived only from immutable preparation inputs.
    static core::Status key(const AOT32CacheIdentity& identity, std::string& out);

    // Writes artifact + manifest using temporary files, fsync and rename. A
    // crash between renames leaves a cache miss, never a trusted partial entry.
    static core::Status storeAtomic(const std::string& artifactPath,
                                    const AOT32Artifact& artifact,
                                    const AOT32ArtifactManifest& manifest);

    // Loads only when the sidecar manifest exactly matches `expected` and the
    // AOT32 image itself validates. Stale/missing entries return NotFound.
    static core::Status loadValidated(const std::string& artifactPath,
                                      const AOT32CacheIdentity& expected,
                                      AOT32Artifact& artifact,
                                      AOT32ArtifactManifest* manifest = nullptr);

    static std::string manifestPath(std::string_view artifactPath);
};

}  // namespace mosaic::legacy32
