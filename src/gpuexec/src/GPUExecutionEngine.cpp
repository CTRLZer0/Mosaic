/*
 * Mosaic — Metal XEC execution backend
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: deterministic non-Apple fallback for the Metal XEC backend.
 * Changelog:
 * - 2026-08-31: report persistent-session unavailability off Apple platforms.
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

    [[nodiscard]] std::unique_ptr<GPUExecutionSession> createSession(
        const SessionDescriptor&,
        std::string& diagnostic) override {
        diagnostic = "Metal compute is unavailable on this platform";
        return nullptr;
    }
};

}  // namespace

std::unique_ptr<GPUExecutionEngine> GPUExecutionEngine::create() {
    return std::make_unique<UnavailableGPUExecutionEngine>();
}

}  // namespace mosaic::gpuexec
#endif
