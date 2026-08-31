/*
 * Mosaic — Android platform backend implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Android semantic services backed directly by Mosaic core facilities.
 * Changelog:
 * - 2026-08-31: gate Apple Activity window creation on NativeMetal + IOSurface presentation.
 * - 2026-08-31: route Mosaic-owned Android framework UI directly to Native Metal.
 * - 2026-08-31: prefer existing ANGLE/MoltenVK Metal providers and IOSurface presentation.
 * - 2026-08-31: accept the host WindowServer instead of creating parallel production state.
 * - 2026-08-31: bound window geometry before integer protocol conversion.
 * - 2026-08-31: publish Android IOSurfaces from authoritative WindowServer state.
 * - 2026-08-31: keep Android device-protected storage inside the existing writable app root.
 * - 2026-08-31: reuse WindowServer for Android window/focus/input state.
 * - 2026-08-31: compose ApplicationContainer, VFS, sandbox, process transport and graphics.
 */
#include <mosaic/android/AndroidPlatformBackend.h>

#include <mosaic/core/GuestWindowProtocol.h>
#include <mosaic/graphics/GraphicsBackendC.h>
#include <mosaic/graphics/PresentationBridge.h>

#include <cmath>
#include <filesystem>
#include <limits>
#include <utility>

namespace mosaic::android {
namespace {

namespace fs = std::filesystem;

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status unavailable(std::string_view service) {
    return core::Status::error(core::StatusCode::InternalError,
                               std::string(service) + " backend is unavailable");
}

bool safeGuestMount(std::string_view path) {
    return process::SandboxPolicy::isSafeAbsolutePath(path) && path != "/";
}

std::string normalizedAbsolute(std::string_view path) {
    return fs::absolute(fs::path(path)).lexically_normal().string();
}

core::Status ensurePrivateDirectory(const fs::path& path) {
    std::error_code error;
    fs::create_directories(path, error);
    if (error) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "failed to create Android private storage directory");
    }
    const auto state = fs::symlink_status(path, error);
    if (error || !fs::is_directory(state) || fs::is_symlink(state)) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Android private storage root is not a real directory");
    }
    return core::Status::ok();
}

bool frameCoordinate(double value, int64_t& output) {
    constexpr double limit = static_cast<double>(core::kGuestWindowMaximumCoordinate);
    if (!std::isfinite(value) || value < -limit || value > limit) return false;
    output = static_cast<int64_t>(std::llround(value));
    return true;
}

uint32_t graphicsAPI(AndroidGraphicsAPI api) {
    switch (api) {
        case AndroidGraphicsAPI::PlatformUI: return MOSAICGraphicsAPIMetal;
        case AndroidGraphicsAPI::OpenGLES: return MOSAICGraphicsAPIOpenGLES;
        case AndroidGraphicsAPI::Vulkan: return MOSAICGraphicsAPIVulkan;
        case AndroidGraphicsAPI::Raster: return MOSAICGraphicsAPIRaster;
    }
    return MOSAICGraphicsAPIUnknown;
}

uint32_t preferredBackend(AndroidGraphicsAPI api) noexcept {
    // These are not Android implementations. They are the existing Mosaic
    // providers staged from third_party by tools/stage_graphics_providers.py.
    // The generic graphics registry still validates availability, quarantine
    // and runtime readiness and supplies its own fallback chain.
    switch (api) {
        case AndroidGraphicsAPI::PlatformUI:
            return MOSAICGraphicsBackendNativeMetal;
        case AndroidGraphicsAPI::OpenGLES:
            return MOSAICGraphicsBackendANGLE;
        case AndroidGraphicsAPI::Vulkan:
            return MOSAICGraphicsBackendMoltenVK;
        case AndroidGraphicsAPI::Raster:
            return MOSAICGraphicsBackendNativeCoreGraphics;
    }
    return MOSAIC_GRAPHICS_BACKEND_AUTOMATIC;
}

bool metalBackedBackend(uint32_t backend) noexcept {
    return backend == MOSAICGraphicsBackendNativeMetal ||
           backend == MOSAICGraphicsBackendANGLE ||
           backend == MOSAICGraphicsBackendMoltenVK ||
           backend == MOSAICGraphicsBackendDawnMetal;
}

bool hardwareBackend(uint32_t backend) noexcept {
    return backend != MOSAICGraphicsBackendSoftwareRaster &&
           backend != MOSAICGraphicsBackendHeadless &&
           backend != MOSAIC_GRAPHICS_BACKEND_AUTOMATIC;
}

core::Status selectPresentation(AndroidGraphicsSelection& out) {
    graphics::PresentationRequirements requirements;
    requirements.requireGPU = true;
    requirements.requireCrossProcess = true;
    requirements.preferZeroCopy = true;
    requirements.preferLowLatency = true;
    requirements.allowCPUReadback = false;
    requirements.allowHeadless = false;

    const auto selected = graphics::PresentationBridge::selectTransport(requirements);
    if (!selected.has_value()) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Android requires Mosaic GPU cross-process presentation");
    }

    out.presentationTransport = static_cast<uint32_t>(*selected);
    out.presentationName.assign(graphics::PresentationBridge::transportName(*selected));
    return core::Status::ok();
}

const char* priorityName(AndroidLogPriority priority) {
    switch (priority) {
        case AndroidLogPriority::Verbose: return "V";
        case AndroidLogPriority::Debug: return "D";
        case AndroidLogPriority::Info: return "I";
        case AndroidLogPriority::Warn: return "W";
        case AndroidLogPriority::Error: return "E";
        case AndroidLogPriority::Fatal: return "F";
    }
    return "?";
}

}  // namespace

core::Status MosaicAndroidBackend::create(MosaicAndroidBackendConfig config,
                                          MosaicAndroidBackend& out) {
    if (!process::ApplicationContainer::validAppKey(config.packageName)) {
        return invalid("Android package name cannot be used as a Mosaic container key");
    }
    if (config.storageRoot.empty() || config.packageRoot.empty()) {
        return invalid("Android backend requires storage and package roots");
    }

    const fs::path storage(config.storageRoot);
    const fs::path packageRoot(config.packageRoot);
    if (!storage.is_absolute() || !packageRoot.is_absolute()) {
        return invalid("Android backend roots must be absolute");
    }

    std::error_code ec;
    if (!fs::is_directory(packageRoot, ec) || ec) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "Android package root is not an accessible directory");
    }

    config.storageRoot = normalizedAbsolute(config.storageRoot);
    config.packageRoot = normalizedAbsolute(config.packageRoot);
    if (config.transport == nullptr) {
        config.transport = std::make_shared<process::ProcessTransport>();
    }

    process::ApplicationContainer container;
    process::ApplicationContainerConfig containerConfig;
    containerConfig.storageRoot = config.storageRoot;
    containerConfig.appKey = config.packageName;
    containerConfig.guestHome = "/data/user/0/" + config.packageName;
    containerConfig.schemaVersion = config.containerSchemaVersion;
    auto status = process::ApplicationContainer::open(std::move(containerConfig), container);
    if (!status) return status;

    vfs::VirtualFileSystem vfs;
    const auto& layout = container.layout();
    const std::string home = "/data/user/0/" + config.packageName;
    const std::string legacyHome = "/data/data/" + config.packageName;
    const std::string deviceProtected = "/data/user_de/0/" + config.packageName;
    const std::string external = "/storage/emulated/0/Android/data/" + config.packageName;
    const std::string legacyExternal = "/sdcard/Android/data/" + config.packageName;
    const fs::path deviceProtectedHost = fs::path(layout.home) / ".android-device-protected";
    status = ensurePrivateDirectory(deviceProtectedHost);
    if (!status) return status;

    // Longest-prefix routing in Mosaic VFS lets special Android directories
    // override the broader application home without a second path engine.
    vfs.mount(home, layout.home);
    vfs.mount(legacyHome, layout.home);
    vfs.mount(home + "/cache", layout.caches);
    vfs.mount(legacyHome + "/cache", layout.caches);
    vfs.mount(deviceProtected, deviceProtectedHost.string());
    vfs.mount("/data/local/tmp", layout.temporary);
    vfs.mount("/tmp", layout.temporary);
    vfs.mount(external + "/files", layout.documents);
    vfs.mount(external + "/cache", layout.caches);
    vfs.mount(legacyExternal + "/files", layout.documents);
    vfs.mount(legacyExternal + "/cache", layout.caches);

    std::vector<std::string> readOnlyRoots;
    std::vector<std::string> executableRoots;
    readOnlyRoots.reserve(config.systemMounts.size());
    executableRoots.reserve(config.systemMounts.size());
    for (auto& mount : config.systemMounts) {
        if (!safeGuestMount(mount.guestPath) || mount.hostPath.empty()) {
            return invalid("Android system mount is invalid");
        }
        const fs::path host(mount.hostPath);
        if (!host.is_absolute()) {
            return invalid("Android system mount host path must be absolute");
        }
        mount.hostPath = normalizedAbsolute(mount.hostPath);
        if (!fs::is_directory(mount.hostPath, ec) || ec) {
            return core::Status::error(core::StatusCode::NotFound,
                                       "Android system mount host directory is unavailable");
        }
        vfs.mount(mount.guestPath, mount.hostPath);
        readOnlyRoots.push_back(mount.hostPath);
        if (mount.executable) executableRoots.push_back(mount.hostPath);
    }

    process::SandboxPolicy sandbox(config.sandboxMode);
    auto roots = container.sandboxRoots(config.packageRoot,
                                        std::move(readOnlyRoots),
                                        std::move(executableRoots));
    status = sandbox.configure(std::move(roots));
    if (!status) return status;

    windowserver::WindowServer* sharedWindowServer = config.windowServer;

    MosaicAndroidBackend candidate;
    candidate.config_ = std::move(config);
    candidate.container_ = std::move(container);
    candidate.sandbox_ = std::move(sandbox);
    candidate.vfs_ = std::move(vfs);
    if (sharedWindowServer != nullptr) {
        candidate.windowServer_ = sharedWindowServer;
    } else {
        // Standalone tests/tools still get the real Mosaic WindowServer, never
        // an Android-specific window model. Production hosts should inject the
        // workspace-owned server above so all runtimes share one authority.
        candidate.ownedWindowServer_ = std::make_unique<windowserver::WindowServer>();
        candidate.windowServer_ = candidate.ownedWindowServer_.get();
    }
    out = std::move(candidate);
    return core::Status::ok();
}

core::Status MosaicAndroidBackend::resolvePath(std::string_view guestPath,
                                               process::SandboxAccess access,
                                               std::string& hostPath) const {
    hostPath.clear();
    if (!process::SandboxPolicy::isSafeAbsolutePath(guestPath)) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Android guest path is unsafe");
    }

    if (auto mounted = vfs_.resolve(guestPath); mounted.has_value()) {
        hostPath = fs::path(*mounted).lexically_normal().string();
    } else {
        auto status = container_.translateGuestPath(guestPath, hostPath);
        if (!status) return status;
    }

    if (!sandbox_.allows(hostPath, access)) {
        hostPath.clear();
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Android path access denied by Mosaic sandbox");
    }
    return core::Status::ok();
}

process::ProcessIOStatus MosaicAndroidBackend::writeLog(AndroidLogPriority priority,
                                                        std::string_view tag,
                                                        std::string_view message) {
    if (config_.transport == nullptr) return process::ProcessIOStatus::Closed;
    std::string line;
    line.reserve(tag.size() + message.size() + 8);
    line.push_back(priorityName(priority)[0]);
    line.push_back('/');
    line.append(tag.empty() ? "Android" : tag);
    line.append(": ");
    line.append(message);
    line.push_back('\n');
    const bool error = priority == AndroidLogPriority::Error ||
                       priority == AndroidLogPriority::Fatal;
    return config_.transport->writeOutput(error ? process::ProcessStream::Stderr
                                                : process::ProcessStream::Stdout,
                                          line);
}

std::vector<process::ProcessSignal> MosaicAndroidBackend::takeSignals(size_t maximum) {
    if (config_.transport == nullptr) return {};
    return config_.transport->takeSignals(maximum);
}

core::Status MosaicAndroidBackend::selectGraphicsBackend(AndroidGraphicsAPI api,
                                                         bool presentation,
                                                         AndroidGraphicsSelection& out) const {
    out = {};
    MOSAICGraphicsBackendRequirements requirements{};
    requirements.guestAPI = graphicsAPI(api);
    requirements.presentation = presentation ? 1 : 0;
    requirements.offscreen = presentation ? 0 : 1;
    requirements.compute = api == AndroidGraphicsAPI::Vulkan ? 1 : 0;
    // Vulkan has no GL-style shared-context contract. Requiring it here used to
    // reject Mosaic's existing MoltenVK provider even when it was ready.
    requirements.sharedContexts = api == AndroidGraphicsAPI::OpenGLES ? 1 : 0;
    requirements.externalMemory = 0;
    requirements.allowTranslation = 1;
    requirements.allowSoftware = 1;
    requirements.allowHeadless = presentation ? 0 : 1;

    uint32_t backend = MOSAIC_GRAPHICS_BACKEND_AUTOMATIC;
    if (!MOSAICGraphicsSelectBackend(&requirements, preferredBackend(api), &backend)) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "no Mosaic graphics backend satisfies Android requirements");
    }

    const char* name = MOSAICGraphicsBackendGetName(backend);
    out.mosaicBackend = backend;
    out.backendName = name != nullptr ? name : "unknown";
    out.hardwareAccelerated = hardwareBackend(backend);
    out.metalBacked = metalBackedBackend(backend);

    if (presentation) {
        auto status = selectPresentation(out);
        if (!status) return status;
    }
    return core::Status::ok();
}

AndroidWindowID MosaicAndroidBackend::createWindow(std::string title,
                                                   windowserver::WindowFrame frame) {
    if (windowServer_ == nullptr) return 0;

#if defined(__APPLE__)
    // Creating an Android top-level window is the first point where framework UI
    // becomes presentable. Resolve the existing Mosaic graphics stack here so
    // an Activity can never acquire WindowServer identity and then silently use
    // a parallel Android renderer. The provider/presentation implementations
    // remain entirely owned by mosaic::graphics and the shared mobile compositor.
    if (!platformGraphicsReady_) {
        AndroidGraphicsSelection selection;
        const auto status = selectGraphicsBackend(AndroidGraphicsAPI::PlatformUI,
                                                  true, selection);
        if (!status || !selection.hardwareAccelerated || !selection.metalBacked ||
            selection.mosaicBackend != MOSAICGraphicsBackendNativeMetal ||
            selection.presentationTransport != static_cast<uint32_t>(
                graphics::PresentationTransport::IOSurface)) {
            return 0;
        }
        platformGraphics_ = std::move(selection);
        platformGraphicsReady_ = true;
    }
#endif

    return windowServer_->createWindow(std::move(title), frame);
}

core::Status MosaicAndroidBackend::mutateWindow(AndroidWindowID id,
                                                windowserver::WindowMutation mutation) {
    if (windowServer_ == nullptr) return unavailable("window server");
    return windowServer_->mutateWindow(id, std::move(mutation));
}

core::Status MosaicAndroidBackend::destroyWindow(AndroidWindowID id) {
    if (windowServer_ == nullptr) return unavailable("window server");
    return windowServer_->destroyWindow(id);
}

windowserver::WindowSnapshot MosaicAndroidBackend::windowSnapshot() const {
    return windowServer_ == nullptr ? windowserver::WindowSnapshot{} : windowServer_->snapshot();
}

bool MosaicAndroidBackend::routeWindowInput(const input::InputEvent& event,
                                            const AndroidWindowInputHandler& handler) const {
    return windowServer_ != nullptr && windowServer_->routeInput(event, handler);
}

process::ProcessIOStatus MosaicAndroidBackend::publishWindowSurface(
    const AndroidWindowSurface& surface) {
    if (config_.transport == nullptr || windowServer_ == nullptr)
        return process::ProcessIOStatus::Closed;

    const auto descriptor = windowServer_->window(surface.windowID);
    if (!descriptor.has_value() || descriptor->zOrder >
            static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
        return process::ProcessIOStatus::Invalid;
    }

    core::GuestWindowSurfaceUpdate update;
    update.surfaceID = surface.surfaceID;
    update.surfaceWidth = surface.surfaceWidth;
    update.surfaceHeight = surface.surfaceHeight;
    update.inputKey = surface.inputKey;
    update.windowID = descriptor->id;
    if (!frameCoordinate(descriptor->frame.x, update.x) ||
        !frameCoordinate(descriptor->frame.y, update.y) ||
        !frameCoordinate(descriptor->frame.width, update.width) ||
        !frameCoordinate(descriptor->frame.height, update.height)) {
        return process::ProcessIOStatus::Invalid;
    }
    update.zOrder = static_cast<int64_t>(descriptor->zOrder);
    update.visible = descriptor->visible;
    update.alive = surface.alive;
    update.screenWidth = surface.screenWidth;
    update.screenHeight = surface.screenHeight;

    std::string line = core::encodeGuestWindowSurfaceUpdate(update);
    if (line.empty()) return process::ProcessIOStatus::Invalid;
    line.push_back('\n');
    return config_.transport->writeOutput(process::ProcessStream::Stdout, line);
}

}  // namespace mosaic::android
