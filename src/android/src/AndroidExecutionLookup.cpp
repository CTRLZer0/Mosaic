/*
 * Mosaic — Android execution metadata lookup bridge.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Reuses already-loaded DEX metadata for JNI/class-linker consumers.
 * Changelog:
 * - 2026-09-01: expose application class/method lookup without APK re-read.
 */
#include <mosaic/android/AndroidExecution.h>

namespace mosaic::android {

core::Status AndroidExecutionContext::resolveApplicationClass(
    std::string_view classDescriptor,
    DexClassDefinition& out) const {
    const LoadedDex* dex = nullptr;
    return findAppClass(classDescriptor, dex, out);
}

core::Status AndroidExecutionContext::resolveApplicationMethod(
    std::string_view classDescriptor,
    std::string_view name,
    std::string_view prototype,
    DexMethodDefinition& out) const {
    const LoadedDex* dex = nullptr;
    return findAppMethod(classDescriptor, name, prototype, dex, out);
}

}  // namespace mosaic::android
