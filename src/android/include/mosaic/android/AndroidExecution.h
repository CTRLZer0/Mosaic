/*
 * Mosaic — Android interpreted execution context.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: package-scoped DEX execution, object handles and semantic framework
 *         dispatch above the register interpreter. APK bytes are loaded once
 *         per execution context and platform behavior remains in Mosaic.
 * AOSP references:
 * - platform/art/runtime/interpreter
 * - platform/art/runtime/class_linker
 * - platform/art/libdexfile/dex
 * - platform/frameworks/base/core/java/android/app/Activity.java
 * - platform/frameworks/base/core/java/android/view/SurfaceView.java
 * - platform/frameworks/base/core/java/android/view/Surface.java
 * Changelog:
 * - 2026-09-01: add weak native-method invocation boundary for ACC_NATIVE DEX methods.
 * - 2026-09-01: expose loaded-DEX class/method lookup for JNI registration.
 * - 2026-08-31: retain production platform backend through Surface/NDK lifetimes.
 * - 2026-08-31: expose retained Surface native-window ownership for JNI/NDK handles.
 * - 2026-08-31: expose one SurfaceView/Holder/Surface materialization operation.
 * - 2026-08-31: bind SurfaceView/SurfaceHolder/Surface to Mosaic AndroidNativeWindow.
 * - 2026-08-31: cache method/type/string lookups after validated DEX load.
 * - 2026-08-31: add string/view semantic object state for basic Activity content.
 * - 2026-08-31: initial recursive app/framework invoke executor.
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <mosaic/android/AndroidNativeWindow.h>
#include <mosaic/android/DexInterpreter.h>
#include <mosaic/android/DexMetadata.h>
#include <mosaic/core/Status.h>

namespace mosaic::android {

class AndroidPlatformBackend;
class AndroidNativeMethodInvoker;

using AndroidObjectHandle = uint32_t;

enum class AndroidObjectKind : uint8_t {
    Generic,
    String,
    Activity,
    View,
    TextView,
    SurfaceView,
    SurfaceHolder,
    Surface,
};

struct AndroidExecutionConfig {
    std::filesystem::path apkPath;
    std::vector<std::string> dexEntries;
    uint32_t maximumCallDepth = 128;
    uint64_t maximumStepsPerMethod = 1'000'000;
    uint32_t maximumObjects = 65'536;
};

struct AndroidObjectInfo {
    AndroidObjectHandle handle = 0;
    AndroidObjectKind kind = AndroidObjectKind::Generic;
    std::string classDescriptor;
    std::string stringValue;
    std::string textValue;
    AndroidObjectHandle contextHandle = 0;
    AndroidObjectHandle relatedHandle = 0;
};

struct AndroidActivityWindowBinding {
    AndroidWindowID windowID = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t screenWidth = 0;
    uint32_t screenHeight = 0;
    std::string inputKey;
};

class AndroidExecutionContext {
public:
    AndroidExecutionContext() = default;
    AndroidExecutionContext(const AndroidExecutionContext&) = delete;
    AndroidExecutionContext& operator=(const AndroidExecutionContext&) = delete;

    static core::Status create(AndroidExecutionConfig config,
                               AndroidPlatformBackend* backend,
                               std::shared_ptr<AndroidExecutionContext>& out);
    static core::Status create(AndroidExecutionConfig config,
                               std::shared_ptr<AndroidPlatformBackend> backend,
                               std::shared_ptr<AndroidExecutionContext>& out);

    core::Status allocateObject(std::string_view classDescriptor,
                                AndroidObjectHandle& out);
    const AndroidObjectInfo* object(AndroidObjectHandle handle) const noexcept;

    /// JNI/class-linker consumers reuse the already loaded DEX images instead of
    /// reopening the APK or maintaining a second metadata index.
    core::Status resolveApplicationClass(std::string_view classDescriptor,
                                         DexClassDefinition& out) const;
    core::Status resolveApplicationMethod(std::string_view classDescriptor,
                                          std::string_view name,
                                          std::string_view prototype,
                                          DexMethodDefinition& out) const;

    /// Installs the package-scoped provider for ACC_NATIVE methods. Ownership is
    /// weak by design: the JNI/native runtime may own this execution context and
    /// attaching it here must never form a reference cycle.
    void setNativeMethodInvoker(std::shared_ptr<AndroidNativeMethodInvoker> invoker) noexcept {
        nativeMethodInvoker_ = std::move(invoker);
    }

    core::Status bindActivityWindow(AndroidObjectHandle activity,
                                    AndroidActivityWindowBinding binding);
    core::Status materializeSurfaceView(AndroidObjectHandle context,
                                        AndroidObjectHandle& surfaceView,
                                        AndroidObjectHandle& holder,
                                        AndroidObjectHandle& surface);

    AndroidNativeWindow* nativeWindowForSurface(AndroidObjectHandle surface) noexcept;
    const AndroidNativeWindow* nativeWindowForSurface(AndroidObjectHandle surface) const noexcept;
    std::shared_ptr<AndroidNativeWindow> retainNativeWindowForSurface(
        AndroidObjectHandle surface) const noexcept;

    AndroidObjectHandle contentViewHandle() const noexcept { return contentViewHandle_; }
    std::string_view contentViewText() const noexcept;

    core::Status executeDefinedMethod(std::string_view dexEntryName,
                                      const DexMethodDefinition& method,
                                      std::span<const DexRegister> incomingWords,
                                      DexResult& result);
    core::Status executeActivityOnCreate(std::string_view launcherClassDescriptor,
                                         const DexApkMethodDefinition& method,
                                         AndroidObjectHandle activity,
                                         AndroidObjectHandle savedInstanceState = 0);

    AndroidPlatformBackend* backend() const noexcept { return backend_; }
    bool ownsBackendLifetime() const noexcept { return backendOwner_ != nullptr; }
    size_t loadedDexCount() const noexcept { return dexFiles_.size(); }

private:
    struct LoadedDex {
        std::string entryName;
        std::vector<uint8_t> bytes;
        mutable std::unordered_map<uint32_t, DexMethodReference> methodReferences;
        mutable std::unordered_map<uint32_t, std::string> typeDescriptors;
        mutable std::unordered_map<uint32_t, AndroidObjectHandle> stringObjects;
    };

    class MethodDelegate;

    static core::Status createInternal(AndroidExecutionConfig config,
                                       AndroidPlatformBackend* backend,
                                       std::shared_ptr<AndroidPlatformBackend> owner,
                                       std::shared_ptr<AndroidExecutionContext>& out);

    AndroidObjectInfo* mutableObject(AndroidObjectHandle handle) noexcept;
    core::Status internString(std::string value, AndroidObjectHandle& out);
    core::Status cachedMethodReference(const LoadedDex& dex,
                                       uint32_t methodIndex,
                                       DexMethodReference& out);
    core::Status cachedTypeDescriptor(const LoadedDex& dex,
                                      uint32_t typeIndex,
                                      std::string& out);
    core::Status cachedStringObject(const LoadedDex& dex,
                                    uint32_t stringIndex,
                                    AndroidObjectHandle& out);
    core::Status ensureSurfaceForView(AndroidObjectHandle surfaceView,
                                      AndroidObjectHandle& surfaceOut);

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
    std::shared_ptr<AndroidPlatformBackend> backendOwner_;
    AndroidPlatformBackend* backend_ = nullptr;
    std::weak_ptr<AndroidNativeMethodInvoker> nativeMethodInvoker_;
    std::vector<LoadedDex> dexFiles_;
    std::vector<AndroidObjectInfo> objects_;
    std::unordered_map<std::string, AndroidObjectHandle> internedStrings_;
    std::unordered_map<AndroidObjectHandle, AndroidActivityWindowBinding> activityWindows_;
    std::unordered_map<AndroidObjectHandle, std::shared_ptr<AndroidNativeWindow>> surfaceWindows_;
    AndroidObjectHandle contentViewHandle_ = 0;
};

}  // namespace mosaic::android
