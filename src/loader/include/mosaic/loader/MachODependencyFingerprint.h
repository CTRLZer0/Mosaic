/*
 * Mosaic — Mach-O dependency freshness fingerprint.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: derives a deterministic cache-invalidating token from a resolved
 * private Mach-O graph without embedding translator or AOT artifact policy.
 */
#pragma once

#include <string>

#include <mosaic/core/Status.h>
#include <mosaic/loader/MachODependencyGraph.h>

namespace mosaic::loader {

class MachODependencyFingerprint {
public:
    core::Status compute(const MachODependencyGraphResult& graph,
                         std::string& token) const;
};

}  // namespace mosaic::loader
