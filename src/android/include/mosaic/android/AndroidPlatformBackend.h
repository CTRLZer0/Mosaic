/*
 * Mosaic — Android platform backend contract.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: semantic Android-to-Mosaic platform boundary. Android runtime code
 *         reuses Mosaic core services instead of maintaining parallel VFS,
 *         process, graphics or windowing implementations.
 * Changelog:
 * - 2026-08-31: route Android window identity/focus/input through WindowServer.
 * - 2026-08-31: initial Mosaic-backed platform contract.
 */
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/process/ApplicationContainer.h>
#include <mosaic/process/ProcessTransport.h>
#include <mosaic/process/SandboxPolicy.h>
#include <mosaic/vfs/VirtualFileSystem.h>
#include <mosaic/windowserver/WindowServer.h>

namespace mosaic::android {

enum class AndroidLogPriority : uint8_t { Verbose, Debug, Info, Warn, Error, Fatal };
enum class AndroidGraphicsAPI : uint8_t { OpenGLES, Vulkan, Raster };

struct AndroidGraphicsSelection {
    uint32_t mosaicBackend = UINT32_MAX;
    std::string backendName;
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
};

using AndroidWindowID = windowserver::WindowID;
using AndroidWindowInputHandler = windowserver::WindowServer::InputHandler;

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

    /// Android Activity/Window semantics terminate in Mosaic's authoritative
    /// frontend-independent WindowServer. UIKit/Metal remains a presenter, not
    /// a second owner of identity, focus, z-order or hit testing.
    virtual AndroidWindowID createWindow(std::string title,
                                         windowserver::WindowFrame frame) = 0;
    virtual core::Status mutateWindow(AndroidWindowID id,
                                      windowserver::WindowMutation mutation) = 0;
    virtual core::Status destroyWindow(AndroidWindowID id) = 0;
    virtual windowserver::WindowSnapshot windowSnapshot() const = 0;
    virtual bool routeWindowInput(const input::InputEvent& event,
                                  const AndroidWindowInputHandler& handler) const = 0;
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

    const process::ApplicationContainer& container() const noexcept { return container_; }
    const process::SandboxPolicy& sandbox() const noexcept { return sandbox_; }
    const vfs::VirtualFileSystem& vfs() const noexcept { return vfs_; }
    const windowserver::WindowServer* windowServer() const noexcept { return windowServer_.get(); }

private:
    MosaicAndroidBackendConfig config_;
    process::ApplicationContainer container_;
    process::SandboxPolicy sandbox_;
    vfs::VirtualFileSystem vfs_;
    std::unique_ptr<windowserver::WindowServer> windowServer_;
};

}  // namespace mosaic::android
