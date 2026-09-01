/*
 * Mosaic — unavailable Metal 4 XEC submission runtime
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/gpuexec/Metal4SubmissionRuntime.h>

namespace mosaic::gpuexec {

std::unique_ptr<Metal4SubmissionRuntime> createMetal4SubmissionRuntime(
    size_t,
    std::string& diagnostic) {
    diagnostic =
        "Metal 4 XEC submission runtime was not built; enable the SDK-gated experimental backend";
    return nullptr;
}

}  // namespace mosaic::gpuexec
