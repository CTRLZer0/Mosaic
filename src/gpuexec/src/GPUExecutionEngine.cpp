/*
 * Mosaic — GPU dynamic execution engine
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: non-Apple fallback for the experimental GPU execution engine.
 * Changelog:
 * - 2026-08-31: initial backend-unavailable implementation.
 */
#include <mosaic/gpuexec/GPUExecutionEngine.h>

#if !defined(__APPLE__)
namespace mosaic::gpuexec {
namespace {

class UnavailableGPUExecutionEngine final : public GPUExecutionEngine {
public:
    [[nodiscard]] Capabilities capabilities() const override { return {}; }

    [[nodiscard]] RunResult run(const RunRequest&) override {
        return {
            .status = ExecutionStatus::BackendUnavailable,
            .steps = 0,
            .diagnostic = "Metal compute is unavailable on this platform",
        };
    }
};

}  // namespace

std::unique_ptr<GPUExecutionEngine> GPUExecutionEngine::create() {
    return std::make_unique<UnavailableGPUExecutionEngine>();
}

}  // namespace mosaic::gpuexec
#endif
