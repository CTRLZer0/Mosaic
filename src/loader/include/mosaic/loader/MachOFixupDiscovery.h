/*
 * Mosaic — non-mutating Mach-O fixup discovery.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: reuses Mosaic's chained and legacy dyld fixup decoders to inspect
 * relocation metadata without changing the caller's materialized image. This
 * is intended for AOT discovery, analysis and diagnostics rather than loading.
 */
#pragma once

#include <mosaic/core/Status.h>
#include <mosaic/loader/ChainedFixups.h>

namespace mosaic::loader {

class MappedImage;

class MachOFixupDiscovery {
public:
    /// Parses whichever fixup encoding the image declares and returns the same
    /// FixupRecord model used by Mosaic's real relocation path. Required binds
    /// are resolved to a synthetic analysis-only address on the private image
    /// copy; callers must never treat Bind::targetAddress as executable output.
    core::Status discover(const MappedImage& image,
                          ChainedFixupsInfo& out) const;
};

}  // namespace mosaic::loader
