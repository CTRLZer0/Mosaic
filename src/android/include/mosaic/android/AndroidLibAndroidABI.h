/*
 * Mosaic — Android libandroid.so semantic ABI routing.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: one resolver for guest-visible libandroid.so symbols. Asset APIs are
 *         delegated to AndroidAssetABI; ANativeWindow APIs terminate in the
 *         retained AndroidNativeWindow semantic handle and Mosaic WindowServer.
 * AOSP references:
 * - frameworks/native/libs/android
 * - frameworks/native/libs/nativewindow
 * Changelog:
 * - 2026-09-01: initial unified asset + ANativeWindow resolver.
 */
#pragma once

#include <string_view>

namespace mosaic::android {

bool isAndroidLibAndroidLibrary(std::string_view soname) noexcept;
bool isAndroidLibAndroidSymbol(std::string_view symbol) noexcept;

/// Resolves the supported libandroid.so ABI. Symbols that need live JNI state,
/// including ANativeWindow_fromSurface, remain unresolved until that context is
/// wired into native invocation instead of relying on process-global state.
void* resolveAndroidLibAndroidSymbol(std::string_view symbol) noexcept;

}  // namespace mosaic::android
