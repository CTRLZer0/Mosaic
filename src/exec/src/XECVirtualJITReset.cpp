/*
 * Mosaic — XEC Virtual JIT generation reset
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECVirtualJIT.h>

#include <mutex>

namespace mosaic::exec {

void XECVirtualJITRegistry::clear() {
    std::unique_lock lock(mutex_);
    regions_.clear();
    totalBytes_ = 0;
    // nextGeneration_ deliberately remains monotonic. A translation keyed by a
    // prior runner generation can therefore never alias a newly registered
    // code-cache range after reset.
}

}  // namespace mosaic::exec
