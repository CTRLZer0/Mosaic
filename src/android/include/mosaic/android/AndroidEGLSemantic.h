/*
 * Mosaic — Android EGL semantic surface bridge.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Android EGL object/window/present semantics over AndroidNativeWindow
 *         and AndroidGraphicsSurface. ANGLE remains the sole EGL/GLES provider.
 * AOSP references:
 * - frameworks/native/opengl/libs/EGL
 * - frameworks/native/libs/nativewindow
 */
#pragma once

#include <string_view>

namespace mosaic::android {

/// Resolves only Android EGL lifecycle/WSI symbols that must know about Mosaic
/// native-window identity. Non-semantic EGL/GLES functions remain provider-direct
/// through AndroidNativeGraphicsABI/ANGLE. Returns nullptr for unknown symbols.
void* resolveAndroidEGLSemanticSymbol(std::string_view symbol) noexcept;

}  // namespace mosaic::android
