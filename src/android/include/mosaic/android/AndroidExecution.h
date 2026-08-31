/*
 * Mosaic — Android interpreted execution context.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: package-scoped DEX execution, object handles and semantic invoke
 *         dispatch above the register interpreter. APK bytes are loaded once
 *         per execution context and Android framework calls remain outside the
 *         opcode engine.
 * AOSP references:
 * - platform/art/runtime/interpreter
 * - platform/art/runtime/class_linker
 * - platform/art/libdexfile/dex
 * Changelog:
 * - 2026-08-31: initial recursive app/framework invoke executor.
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/android/DexInterpreter.h>
#include <mosaic/android/DexMetadata.h>
#include <mosaic/core/Status.h>

namespace mosaic::android {

class AndroidPlatformBackend;

using AndroidObjectHandle = uint32_t;

struct AndroidExecutionConfig {
    std::filesystem::path apkPath;
    std::vector<std::string> dexEntries;
    uint32_t maximumCallDepth = 128;
    uint64_t maximumStepsPerMethod = 1'000'000;
    uint32_t maximumObjects = 65'536;
};

struct AndroidObjectInfo {
    AndroidObjectHandle handle = 0;
    std::string classDescriptor;
};

/// Package-scoped runtime above DexInterpreter. This is deliberately not a VM:
/// it owns only interpreted call/object state while platform behavior is
/// delegated into Android semantic services and Mosaic's native backend.
class AndroidExecutionContext {
public:
    AndroidExecutionContext() = default;
    AndroidExecutionContext(const AndroidExecutionContext&) = delete;
    AndroidExecutionContext& operator=(const AndroidExecutionContext&) = delete;

    static core::Status create(AndroidExecutionConfig config,
                               AndroidPlatformBackend* backend,
                               std::shared_ptr<AndroidExecutionContext>& out);

    /// Allocates a stable 32-bit guest reference. Handle zero is always null.
    core::Status allocateObject(std::string_view classDescriptor,
                                AndroidObjectHandle& out);
    const AndroidObjectInfo* object(AndroidObjectHandle handle) const noexcept;

    /// Executes one method definition already resolved by APK preflight.
    core::Status executeDefinedMethod(std::string_view dexEntryName,
                                      const DexMethodDefinition& method,
                                      std::span<const DexRegister> incomingWords,
                                      DexResult& result);

    /// Convenience launcher lifecycle entry. `savedInstanceState` may be zero
    /// for a fresh Activity, matching Android's nullable Bundle contract.
    core::Status executeActivityOnCreate(std::string_view launcherClassDescriptor,
                                         const DexApkMethodDefinition& method,
                                         AndroidObjectHandle activity,
                                         AndroidObjectHandle savedInstanceState = 0);

    AndroidPlatformBackend* backend() const noexcept { return backend_; }
    size_t loadedDexCount() const noexcept { return dexFiles_.size(); }

private:
    struct LoadedDex {
        std::string entryName;
        std::vector<uint8_t> bytes;
    };

    class MethodDelegate;

    core::Status executeDefinedMethodInternal(const LoadedDex& dex,
                                              const DexMethodDefinition& method,
                                              std::span<const DexRegister> incomingWords,
                                              uint32_t depth,
                                              DexResult& result);
    core::Status dispatchInvoke(const LoadedDex& callerDex,
                                const DexInvokeRequest& request,
                                uint32_t depth,
                                DexResult& result);
    core::Status dispatchFramework(const DexMethodReference& reference,
                                   const DexInvokeRequest& request,
                                   DexResult& result);
    core::Status findAppMethod(std::string_view classDescriptor,
                               std::string_view name,
                               std::string_view prototype,
                               const LoadedDex*& dex,
                               DexMethodDefinition& method) const;
    core::Status findAppClass(std::string_view classDescriptor,
                              const LoadedDex*& dex,
                              DexClassDefinition& definition) const;
    core::Status resolveVirtualTarget(AndroidObjectHandle receiver,
                                      std::string_view name,
                                      std::string_view prototype,
                                      const LoadedDex*& dex,
                                      DexMethodDefinition& method,
                                      std::string& frameworkClass) const;
    const LoadedDex* dexByName(std::string_view entryName) const noexcept;

    AndroidExecutionConfig config_;
    AndroidPlatformBackend* backend_ = nullptr;
    std::vector<LoadedDex> dexFiles_;
    std::vector<AndroidObjectInfo> objects_;
};

}  // namespace mosaic::android
