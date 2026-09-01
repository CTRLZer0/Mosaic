/*
 * Mosaic — Metal XEC execution backend
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: deterministic non-Apple fallback for the persistent Metal XEC
 * session/capability contract.
 * Changelog:
 * - 2026-09-01: retire the duplicate one-shot engine facade.
 * - 2026-08-31: report persistent-session unavailability off Apple platforms.
 */
#include <mosaic/gpuexec/GPUExecutionEngine.h>

#if !defined(__APPLE__)
namespace mosaic::gpuexec {

Capabilities queryGPUExecutionCapabilities() {
    return {};
}

std::unique_ptr<GPUExecutionSession> createGPUExecutionSession(
    const SessionDescriptor&,
    std::string& diagnostic) {
    diagnostic = "Metal compute is unavailable on this platform";
    return nullptr;
}

}  // namespace mosaic::gpuexec
#endif
