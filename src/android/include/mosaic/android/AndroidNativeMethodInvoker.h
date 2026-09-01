/*
 * Mosaic — Android native method invocation boundary.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: runtime-neutral bridge from DEX ACC_NATIVE methods to the selected
 *         Android native/JNI execution provider. The DEX executor deliberately
 *         does not depend on JavaVM/JNIEnv or ELF registry details.
 * Changelog:
 * - 2026-09-01: initial native-method invocation boundary.
 */
#pragma once

#include <span>

#include <mosaic/android/DexInterpreter.h>
#include <mosaic/android/DexMetadata.h>
#include <mosaic/core/Status.h>

namespace mosaic::android {

class AndroidNativeMethodInvoker {
public:
    virtual ~AndroidNativeMethodInvoker() = default;

    virtual core::Status invokeNativeMethod(
        const DexMethodDefinition& method,
        std::span<const DexRegister> incomingWords,
        DexResult& result) = 0;
};

}  // namespace mosaic::android
