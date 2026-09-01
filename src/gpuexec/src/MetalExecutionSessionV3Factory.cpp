/*
 * Mosaic — Metal XEC V3 session factory bridge
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: selects the hardened V3 Metal session without duplicating the public
 * GPUExecutionSession contract. Keeping the bridge separate makes backend
 * selection a small, reviewable build-graph change.
 */
#include <mosaic/gpuexec/GPUExecutionEngine.h>

#if defined(__APPLE__)
namespace mosaic::gpuexec {

[[nodiscard]] std::unique_ptr<GPUExecutionSession> createGPUExecutionSessionV3(
    const SessionDescriptor& descriptor,
    std::string& diagnostic);

std::unique_ptr<GPUExecutionSession> createGPUExecutionSession(
    const SessionDescriptor& descriptor,
    std::string& diagnostic) {
    return createGPUExecutionSessionV3(descriptor, diagnostic);
}

}  // namespace mosaic::gpuexec
#endif
