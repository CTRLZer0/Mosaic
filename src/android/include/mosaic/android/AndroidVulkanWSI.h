/*
 * Mosaic — Android Vulkan WSI semantic bridge.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: maps VK_KHR_android_surface and VK_KHR_swapchain semantics onto
 *         Mosaic ANativeWindow + indexed shared IOSurface transport while all
 *         rendering commands and VkImage objects remain owned by MoltenVK.
 * AOSP references:
 * - frameworks/native/vulkan/libvulkan
 * - frameworks/native/libs/nativewindow
 */
#pragma once

#include <string_view>

namespace mosaic::android {

/// Resolves Android surface/swapchain and proc-address functions that must not
/// bypass Mosaic's WindowServer/shared-surface path. Returns nullptr for normal
/// provider-direct Vulkan commands.
void* resolveAndroidVulkanSemanticSymbol(std::string_view symbol) noexcept;

/// Whether a Vulkan symbol requires Mosaic WSI semantics rather than direct
/// MoltenVK dispatch. Used by the Android ELF/linker router.
bool isAndroidVulkanSemanticSymbol(std::string_view symbol) noexcept;

}  // namespace mosaic::android
