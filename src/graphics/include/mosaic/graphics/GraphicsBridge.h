/*
 * Mosaic — graphics backend selection.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: native Metal capability and compatibility-backend policy.
 * Changelog:
 * - 2026-08-27: expose the real host Metal device capability.
 */
#pragma once

#include <string_view>

namespace mosaic::graphics {

enum class Backend {
    // Preferred for new rendering work. On iPadOS this is the native GPU
    // device exposed by Metal; no API translation is required.
    NativeMetal,
    // Compatibility path for OpenGL ES guests. ANGLE translates GLES calls
    // to Metal and is preferred over the legacy EAGL-only fallback once it is
    // bundled for the target profile.
    Angle,
    // Opt-in path for applications that already speak Vulkan. MoltenVK maps
    // Vulkan to Metal and is not needed for OpenGL guests such as MemDBG.
    MoltenVK,
};

class GraphicsBridge {
public:
    void* forwardMetalDevice();
    void setPreferredBackend(Backend backend);
    Backend preferredBackend() const { return backend_; }
    static bool supportsBackend(Backend backend);
    static bool nativeMetalAvailable();

private:
    Backend backend_ = Backend::NativeMetal;
};

}  // namespace mosaic::graphics
