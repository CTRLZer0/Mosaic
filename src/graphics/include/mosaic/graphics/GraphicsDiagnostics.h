/*
 * Mosaic — graphics backend diagnostics.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: stable diagnostic state for render backends and presentation transports.
 * Changelog:
 * - 2026-08-30: initial backend state and report API.
 */
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include <mosaic/graphics/GraphicsBridge.h>
#include <mosaic/graphics/PresentationBridge.h>

namespace mosaic::graphics {

enum class RuntimeState : uint8_t {
    Unavailable = 0,
    Discovered = 1,
    Ready = 2,
};

struct BackendDiagnostic {
    Backend backend = Backend::Headless;
    RuntimeState state = RuntimeState::Unavailable;
    std::string_view name;
    std::string_view reason;
};

struct PresentationDiagnostic {
    PresentationTransport transport = PresentationTransport::Headless;
    RuntimeState state = RuntimeState::Unavailable;
    std::string_view name;
    std::string_view reason;
};

class GraphicsDiagnostics {
public:
    static BackendDiagnostic backend(Backend backend);
    static PresentationDiagnostic presentation(PresentationTransport transport);
    static std::vector<BackendDiagnostic> backends();
    static std::vector<PresentationDiagnostic> presentations();

    // Text format is deterministic and intended for runner logs / Device Lab.
    // It deliberately avoids JSON dependencies in the graphics hot module.
    static std::string report();
};

std::string_view runtimeStateName(RuntimeState state) noexcept;

}  // namespace mosaic::graphics
