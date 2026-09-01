/*
 * Mosaic — JNI registered-native DEX invoker.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Marshals DEX ACC_NATIVE calls into JNI AArch64 integer/reference ABI
 *         arguments and executes registered guest functions through the shared
 *         AndroidNativeCallGate. Floating-point ABI is deliberately fail-closed.
 * Changelog:
 * - 2026-09-01: initial RegisterNatives-to-DEX invocation bridge.
 */
#pragma once

#include <memory>

#include <mosaic/android/AndroidNativeMethodInvoker.h>

namespace mosaic::android {

class AndroidExecutionContext;
class AndroidJniRuntime;
class AndroidNativeCallGate;

class AndroidJniMethodInvoker final
    : public AndroidNativeMethodInvoker,
      public std::enable_shared_from_this<AndroidJniMethodInvoker> {
public:
    AndroidJniMethodInvoker(const AndroidJniMethodInvoker&) = delete;
    AndroidJniMethodInvoker& operator=(const AndroidJniMethodInvoker&) = delete;

    static core::Status create(
        std::shared_ptr<AndroidExecutionContext> execution,
        std::shared_ptr<AndroidJniRuntime> runtime,
        std::shared_ptr<AndroidNativeCallGate> callGate,
        std::shared_ptr<AndroidJniMethodInvoker>& out);

    core::Status invokeNativeMethod(
        const DexMethodDefinition& method,
        std::span<const DexRegister> incomingWords,
        DexResult& result) override;

private:
    struct Impl;
    explicit AndroidJniMethodInvoker(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}  // namespace mosaic::android
