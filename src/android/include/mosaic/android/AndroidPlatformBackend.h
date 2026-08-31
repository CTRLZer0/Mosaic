/*
 * Mosaic — Android platform backend contract.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: semantic Android-to-Mosaic platform boundary. Android runtime code
 *         reuses Mosaic core services instead of maintaining parallel VFS,
 *         process, graphics, surface or windowing implementations.
 * Changelog:
 * - 2026-08-31: centralize WindowServer metadata and pending SurfaceSlot announcement retries.
 * - 2026-08-31: make Mosaic SurfaceSlot the primary Android cross-process frame transport.
 * - 2026-08-31: retain the resolved Metal-first platform UI pipeline per backend.
 * - 2026-08-31: distinguish Mosaic-owned Android UI rendering from guest GLES/Vulkan APIs.
 * - 2026-08-31: bind Android graphics selection to Mosaic provider/presentation policy.
 * - 2026-08-31: allow Android sessions to share the host WindowServer instance.
 * - 2026-08-31: publish Android surfaces from authoritative WindowServer state.
 * - 2026-08-31: route Android window identity/focus/input through WindowServer.
 * - 2026-08-31: initial Mosaic-backed platform contract.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/core/SurfaceSlotFile.h>
#include <mosaic/process/ApplicationContainer.h>
#include <mosaic/process/ProcessTransport.h>
#include <mosaic/process/SandboxPolicy.h>
#include <mosaic/vfs/VirtualFileSystem.h>
#include <mosaic/windowserver/WindowServer.h>

namespace mosaic::android {

enum class AndroidLogPriority : uint8_t { Verbose, Debug, Info, Warn, Error, Fatal };

enum class AndroidGraphicsAPI : uint8_t {
    PlatformUI,
    OpenGLES,
    Vulkan,
    Raster,
};

struct AndroidGraphicsSelection {
    uint32_t mosaicBackend = UINT32_MAX;
    std::string backendName;
    uint32_t presentationTransport = UINT32_MAX;
    std::string presentationName;
    bool hardwareAccelerated = false;
    bool metalBacked = false;
};

struct AndroidSystemMount {
    std::string guestPath;
    std::string hostPath;
    bool executable = false;
};

struct MosaicAndroidBackendConfig {
    std::string storageRoot;
    std::string packageName;
    std::string packageRoot;
    uint32_t containerSchemaVersion = 1;
    process::SandboxMode sandboxMode = process::SandboxMode::Strict;
    std::vector<AndroidSystemMount> systemMounts;
    std::shared_ptr<process::ProcessTransport> transport;

    /// Shared app-group directory used by Mosaic's existing SurfaceSlot
    /// transport. Production AOT runners should pass the same
    /// MosaicRunner/surfaces directory already used by Qt QPA. Standalone
    /// tests/tools may omit it and receive a directory under the Mosaic
    /// application container temporary root.
    std::string surfaceSlotRoot;

    /// Preferred production path: use the same WindowServer already owned by
    /// the Mosaic workspace/session host. A private instance is created only
    /// for standalone tests/tools that do not supply a host server.
    windowserver::WindowServer* windowServer = nullptr;
};

using AndroidWindowID = windowserver::WindowID;
using AndroidWindowInputHandler = windowserver::WindowServer::InputHandler;

struct AndroidWindowSurface {
    uint32_t surfaceID = 0;
    uint32_t surfaceWidth = 0;
    uint32_t surfaceHeight = 0;
    std::string inputKey;
    AndroidWindowID windowID = 0;
    uint32_t screenWidth = 0;
    uint32_t screenHeight = 0;
    bool alive = true;
};

class AndroidPlatformBackend {
public:
    virtual ~AndroidPlatformBackend() = default;

    virtual core::Status resolvePath(std::string_view guestPath,
                                     process::SandboxAccess access,
                                     std::string& hostPath) const = 0;
    virtual process::ProcessIOStatus writeLog(AndroidLogPriority priority,
                                              std::string_view tag,
                                              std::string_view message) = 0;
    virtual std::vector<process::ProcessSignal> takeSignals(size_t maximum) = 0;

    virtual core::Status selectGraphicsBackend(AndroidGraphicsAPI api,
                                               bool presentation,
                                               AndroidGraphicsSelection& out) const = 0;

    virtual AndroidWindowID createWindow(std::string title,
                                         windowserver::WindowFrame frame) = 0;
    virtual core::Status mutateWindow(AndroidWindowID id,
                                      windowserver::WindowMutation mutation) = 0;
    virtual core::Status destroyWindow(AndroidWindowID id) = 0;
    virtual windowserver::WindowSnapshot windowSnapshot() const = 0;
    virtual bool routeWindowInput(const input::InputEvent& event,
                                  const AndroidWindowInputHandler& handler) const = 0;

    /// Low-level compatibility path for publishing a concrete IOSurface or a
    /// metadata-only generic window record. New cross-runner UI should use the
    /// SurfaceSlot methods below.
    virtual process::ProcessIOStatus publishWindowSurface(
        const AndroidWindowSurface& surface) = 0;

    /// Publishes authoritative WindowServer metadata and, when a SurfaceSlot
    /// exists but has not reached the host yet, announces its path. This is the
    /// single retry primitive used by lifecycle and frame backpressure paths.
    virtual core::Status flushWindowPresentation(AndroidWindowID windowID,
                                                  std::string_view inputKey,
                                                  uint32_t screenWidth,
                                                  uint32_t screenHeight,
                                                  bool alive) = 0;

    virtual core::Status publishWindowBGRA(AndroidWindowID windowID,
                                           std::span<const uint8_t> pixels,
                                           uint32_t width,
                                           uint32_t height,
                                           uint32_t sourceStride,
                                           std::string_view inputKey,
                                           uint32_t screenWidth,
                                           uint32_t screenHeight) = 0;
};

class MosaicAndroidBackend final : public AndroidPlatformBackend {
public:
    MosaicAndroidBackend() = default;
    static core::Status create(MosaicAndroidBackendConfig config,
                               MosaicAndroidBackend& out);

    core::Status resolvePath(std::string_view guestPath,
                             process::SandboxAccess access,
                             std::string& hostPath) const override;
    process::ProcessIOStatus writeLog(AndroidLogPriority priority,
                                      std::string_view tag,
                                      std::string_view message) override;
    std::vector<process::ProcessSignal> takeSignals(size_t maximum) override;
    core::Status selectGraphicsBackend(AndroidGraphicsAPI api,
                                       bool presentation,
                                       AndroidGraphicsSelection& out) const override;

    AndroidWindowID createWindow(std::string title,
                                 windowserver::WindowFrame frame) override;
    core::Status mutateWindow(AndroidWindowID id,
                              windowserver::WindowMutation mutation) override;
    core::Status destroyWindow(AndroidWindowID id) override;
    windowserver::WindowSnapshot windowSnapshot() const override;
    bool routeWindowInput(const input::InputEvent& event,
                          const AndroidWindowInputHandler& handler) const override;
    process::ProcessIOStatus publishWindowSurface(
        const AndroidWindowSurface& surface) override;
    core::Status flushWindowPresentation(AndroidWindowID windowID,
                                          std::string_view inputKey,
                                          uint32_t screenWidth,
                                          uint32_t screenHeight,
                                          bool alive) override;
    core::Status publishWindowBGRA(AndroidWindowID windowID,
                                   std::span<const uint8_t> pixels,
                                   uint32_t width,
                                   uint32_t height,
                                   uint32_t sourceStride,
                                   std::string_view inputKey,
                                   uint32_t screenWidth,
                                   uint32_t screenHeight) override;

    const process::ApplicationContainer& container() const noexcept { return container_; }
    const process::SandboxPolicy& sandbox() const noexcept { return sandbox_; }
    const vfs::VirtualFileSystem& vfs() const noexcept { return vfs_; }
    const windowserver::WindowServer* windowServer() const noexcept { return windowServer_; }
    windowserver::WindowServer* windowServer() noexcept { return windowServer_; }
    bool ownsWindowServer() const noexcept { return ownedWindowServer_ != nullptr; }
    const std::string& surfaceSlotRoot() const noexcept { return config_.surfaceSlotRoot; }
    const AndroidGraphicsSelection* platformGraphicsSelection() const noexcept {
        return platformGraphicsReady_ ? &platformGraphics_ : nullptr;
    }

private:
    struct SurfaceSlotRecord {
        core::SurfaceSlotFile file;
        uint32_t width = 0;
        uint32_t height = 0;
        bool announced = false;
    };

    MosaicAndroidBackendConfig config_;
    process::ApplicationContainer container_;
    process::SandboxPolicy sandbox_;
    vfs::VirtualFileSystem vfs_;
    std::unique_ptr<windowserver::WindowServer> ownedWindowServer_;
    windowserver::WindowServer* windowServer_ = nullptr;
    std::unordered_map<AndroidWindowID, SurfaceSlotRecord> surfaceSlots_;
    AndroidGraphicsSelection platformGraphics_;
    bool platformGraphicsReady_ = false;
};

}  // namespace mosaic::android
