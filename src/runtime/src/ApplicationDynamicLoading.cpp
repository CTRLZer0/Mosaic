// Mosaic — runtime guest image fault-in and dyld-style lookup.
// SPDX-License-Identifier: AGPL-3.0-only
#include <mosaic/runtime/ApplicationRuntime.h>
#include <mosaic/runtime/FrameworkRouteResolver.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <mosaic/objc/RuntimeBridge.h>

#include "ApplicationRuntimeTrace.h"
#include "DynamicGuestExecutionState.h"
#include "GuestClosurePlanner.h"
#include "GuestMemoryMapping.h"
#include "ThreadLocalVariables.h"

namespace mosaic::runtime {
namespace {

bool containsAddress(const loader::MappedImage& image, uint64_t address) {
    return image.offsetForRuntimeAddress(address, 1).has_value();
}

core::Status dynamicError(std::string message) {
    return core::Status::error(core::StatusCode::Unsupported, std::move(message));
}
uint64_t retainHandle(detail::DynamicGuestExecutionState& state,
                      const std::string& path) {
    if (const auto existing = state.handlesByPath.find(path);
        existing != state.handlesByPath.end()) {
        ++state.handleReferences[existing->second];
        return existing->second;
    }
    const uint64_t handle = state.nextHandle++;
    state.handlesByPath.emplace(path, handle);
    state.pathsByHandle.emplace(handle, path);
    state.handleReferences.emplace(handle, 1U);
    return handle;
}

std::optional<routing::Route> routeForDynamicDependency(
    const routing::FrameworkRouter& router,
#if defined(_WIN32)
    const compatibility::ShimRegistry& registry,
#endif
    std::string_view installName) {
#if defined(_WIN32)
    return resolveFrameworkRoute(router, registry, installName);
#else
    if (const auto route = router.resolve(installName)) return *route;
    return std::nullopt;
#endif
}

core::Status synchronizeDynamicGuestMapper(
    detail::DynamicGuestExecutionState& state,
    exec::AArch64GuestServiceCallFrame& frame) {
    if (state.persistentMemory == nullptr || frame.memoryMapper == nullptr) {
        return dynamicError("dynamic guest mapper is unavailable");
    }
    return frame.memoryMapper->ensureRegions(*state.persistentMemory);
}

}  // namespace

core::Status ApplicationRuntime::initializeDynamicGuestState(
    const PreparedApplication& prepared,
    const exec::JITCapabilities& capabilities,
    exec::AArch64HostCallBridge* bridge,
    std::shared_ptr<void> platformSystemProviderState,
    detail::DynamicGuestExecutionState& state) const {
    state.bootstrap = &prepared;
    state.executionCapabilities = capabilities;
    state.bridge = bridge;
    state.platformSystemProviderState = platformSystemProviderState;
    state.allowUnverifiedSignatures = true;
    state.loadedPaths.insert(prepared.plan.application.executablePath);
    for (const auto& guest : prepared.guestImages) {
        state.loadedPaths.insert(guest.plan.path);
    }

    SymbolResolverContext context;
    auto status = populateGuestExports(prepared.guestImages, context);
    if (!status) return status;
    state.guestExports = std::move(context.guestExports);

    auto& mainExports = state.guestExports[prepared.plan.application.executablePath];
    for (const auto& symbol : prepared.plan.mainImage.exports) {
        if (symbol.isReexport()) continue;
        const uint64_t address = symbol.isAbsolute()
            ? symbol.imageOffset
            : prepared.image.loadAddress() + symbol.imageOffset;
        if (!symbol.isAbsolute() &&
            !prepared.image.offsetForRuntimeAddress(address).has_value()) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "main executable export points outside its image");
        }
        mainExports.emplace(symbol.name, address);
    }
    if (bridge != nullptr) {
        state.bridgeMappedBytes = bridge->memoryRegion().size;
    }
    return core::Status::ok();
}

core::Status ApplicationRuntime::faultInDynamicGuestImage(
    detail::DynamicGuestExecutionState& state,
    exec::AArch64GuestServiceCallFrame& frame,
    uint64_t callerAddress, std::string_view requestedInstallName,
    uint64_t mode, uint64_t& handle, bool allowExecutableRoot,
    uint64_t* executableEntryPoint) const {
    (void)mode;
    handle = 0;
    if (executableEntryPoint != nullptr) *executableEntryPoint = 0;
    if (state.bootstrap == nullptr || state.bridge == nullptr ||
        state.persistentMemory == nullptr || frame.memoryMapper == nullptr) {
        return dynamicError("dynamic guest loader is not attached to an active DBT execution");
    }

    // Keep planning, publication and initializers under one recursive loader lock.
    // This prevents other guest threads from observing a half-initialized closure;
    // constructors on this thread can still reenter dlopen safely.
    std::lock_guard lock(state.mutex);
    auto status = synchronizeDynamicGuestMapper(state, frame);
    if (!status) return status;

    const std::string* requesterPath = nullptr;
    const loader::ImageInfo* requesterInfo = nullptr;
    const auto& bootstrap = *state.bootstrap;
    if (containsAddress(bootstrap.image, callerAddress)) {
        requesterPath = &bootstrap.plan.application.executablePath;
        requesterInfo = &bootstrap.plan.mainImage;
    }
    if (requesterPath == nullptr) {
        for (const auto& guest : bootstrap.guestImages) {
            if (containsAddress(guest.image, callerAddress)) {
                requesterPath = &guest.plan.path;
                requesterInfo = &guest.plan.image;
                break;
            }
        }
    }
    if (requesterPath == nullptr) {
        for (const auto& guest : state.images) {
            if (containsAddress(guest.image, callerAddress)) {
                requesterPath = &guest.plan.path;
                requesterInfo = &guest.plan.image;
                break;
            }
        }
    }
    if (requesterPath == nullptr || requesterInfo == nullptr) {
        return dynamicError("dlopen caller does not belong to a loaded guest image");
    }

    detail::FrameworkRouteLookup routeLookup =
        [this](std::string_view installName) -> std::optional<routing::Route> {
#if defined(_WIN32)
            return routeForDynamicDependency(router_, shimRegistry_, installName);
#else
            return routeForDynamicDependency(router_, installName);
#endif
        };
    const compatibility::ShimRegistry* shimRegistry = nullptr;
#if defined(_WIN32)
    shimRegistry = &shimRegistry_;
#endif
    // A framework satisfied by a Mosaic compatibility provider is already
    // resident in the process (re-exported by the signed facade), so dyld's
    // dlopen succeeds without faulting in another guest image.
    if (const auto route = routeLookup(requestedInstallName);
        route.has_value() && !route->forwardsToHost &&
        !route->targetInstallName.empty()) {
        const std::string providerKey =
            "@mosaic-provider:" + route->targetInstallName;
        handle = retainHandle(state, providerKey);
        state.providerHandles.emplace(handle, detail::DynamicGuestExecutionState::ProviderHandle{
            std::string(requestedInstallName), route->targetInstallName,
            DependencyDisposition::CompatibilityLayer, *requesterPath});
        return core::Status::ok();
    }
    detail::GuestClosurePlanner planner(
        bootstrap.plan.application, loader_, signatureVerifier_,
        std::move(routeLookup), state.allowUnverifiedSignatures, {},
        protectedImageMaterializer_.get(), shimRegistry);
    std::vector<GuestImagePlan> plans;
    status = allowExecutableRoot
        ? planner.planDynamicExecutable(
              *requesterPath, *requesterInfo, requestedInstallName, plans)
        : planner.planDynamic(
              *requesterPath, *requesterInfo, requestedInstallName, plans);
    if (!status) return status;
    if (plans.empty()) {
        return dynamicError("dynamic dependency planner produced an empty closure");
    }
    const std::string rootPath = plans.back().path;
    if (state.loadedPaths.contains(rootPath)) {
        if (allowExecutableRoot && executableEntryPoint != nullptr) {
            for (const auto& image : state.images) {
                if (image.plan.path != rootPath) continue;
                const auto entry = image.image.entryPointAddress();
                if (!entry.has_value()) return dynamicError("dynamic executable has no LC_MAIN entry point");
                *executableEntryPoint = *entry;
                break;
            }
        }
        handle = retainHandle(state, rootPath);
        return core::Status::ok();
    }

    std::vector<PreparedGuestImage> newImages;
    std::vector<std::shared_ptr<exec::ExecutableMemory>> newMemories;
    uint64_t rootExecutableEntryPoint = 0;
    newImages.reserve(plans.size());
    newMemories.reserve(plans.size());
    for (const auto& plan : plans) {
        if (state.loadedPaths.contains(plan.path)) continue;
        if (!plan.image.chainedFixups.has_value() && !plan.image.dyldInfo.has_value() &&
            !plan.image.sharedCacheExtracted) {
            return dynamicError("dynamic guest dylib has no supported relocation metadata: " +
                                plan.path);
        }
        auto memory = std::make_shared<exec::ExecutableMemory>();
        status = memory->allocate(plan.mappedImageSize, state.executionCapabilities);
        if (!status) return status;

        PreparedGuestImage guest;
        guest.plan = plan;
        const auto* expectedDigest = plan.image.verifiedSourceDigest.has_value()
            ? &*plan.image.verifiedSourceDigest : nullptr;
        status = loader_.materializeImage(
            plan.path, memory->baseAddress(), guest.image,
            protectedImageMaterializer_.get(), expectedDigest);
        if (!status) return status;
        if (allowExecutableRoot && plan.path == rootPath) {
            const auto entry = guest.image.entryPointAddress();
            if (!entry.has_value())
                return dynamicError("dynamic executable has no LC_MAIN entry point");
            rootExecutableEntryPoint = *entry;
        }
        newImages.push_back(std::move(guest));
        newMemories.push_back(std::move(memory));
    }
    SymbolResolverContext context;
    context.translatedBridge = state.bridge;
    context.platformSystemProviderState = state.platformSystemProviderState.lock();
    context.guestExports = state.guestExports;
    status = populateGuestExports(newImages, context);
    if (!status) return status;

    const loader::SharedCacheGuestImageResolver sharedCacheGuestResolver =
        [&state, &newImages](std::string_view library,
                             uint64_t preferredAddress) -> std::optional<uint64_t> {
        const auto lookup = [&](const loader::MappedImage& image,
                                const loader::ImageInfo& imageInfo)
            -> std::optional<uint64_t> {
            if (!imageInfo.sharedCacheExtracted || imageInfo.installName != library) {
                return std::nullopt;
            }
            if (preferredAddress < image.preferredBaseAddress() ||
                !image.offsetForVMAddress(preferredAddress, 1U).has_value()) {
                return std::nullopt;
            }
            return image.runtimeAddressForVMAddress(preferredAddress);
        };
        for (const auto& guest : newImages) {
            if (const auto address = lookup(guest.image, guest.plan.image)) {
                return address;
            }
        }
        for (const auto& guest : state.images) {
            if (const auto address = lookup(guest.image, guest.plan.image)) {
                return address;
            }
        }
        return std::nullopt;
    };

    for (auto& guest : newImages) {
        const auto resolver = makeSymbolResolver(
            guest.plan.path, guest.plan.dependencies, context);
        status = applyImageFixups(guest.plan.path, guest.image, resolver, guest.fixups,
                                  sharedCacheGuestResolver);
        if (!status) {
            if (context.bridgeFailure.has_value()) return *context.bridgeFailure;
            return status;
        }
        bool threadLocalsPrepared = false;
        status = detail::prepareThreadLocalVariables(
            guest.image, state.retainedRuntimeObjects, threadLocalsPrepared);
        if (!status) return status;
        status = objc::prepareImage(guest.image, guest.objectiveC);
        if (!status) return status;
    }

    for (size_t index = 0; index < newImages.size(); ++index) {
        status = newMemories[index]->installAndProtect(newImages[index].image);
        if (!status) return status;
    }

    const auto bridgeRegion = state.bridge->memoryRegion();
    const size_t previousBridgeMappedBytes = state.bridgeMappedBytes;
    std::vector<exec::AArch64GuestMemoryRegion> pendingRegions;
    if (bridgeRegion.size > previousBridgeMappedBytes) {
        exec::AArch64GuestMemoryRegion tail = bridgeRegion;
        tail.guestBase += previousBridgeMappedBytes;
        tail.hostBase += previousBridgeMappedBytes;
        tail.size -= previousBridgeMappedBytes;
        pendingRegions.push_back(tail);
    }
    for (const auto& guest : newImages) {
        status = detail::appendImageMemoryRegions(guest.image, pendingRegions);
        if (!status) return status;
    }
    if (pendingRegions.size() >
            state.persistentMemory->max_size() - state.persistentMemory->size() ||
        newMemories.size() > state.memories.max_size() - state.memories.size()) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "dynamic guest mapping state exceeds host limits");
    }
    try {
        state.persistentMemory->reserve(
            state.persistentMemory->size() + pendingRegions.size());
        state.memories.reserve(state.memories.size() + newMemories.size());
    } catch (const std::bad_alloc&) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "unable to reserve dynamic guest mapping state");
    } catch (const std::length_error&) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "dynamic guest mapping state exceeds host limits");
    }
    status = frame.memoryMapper->mapRegions(pendingRegions);
    if (!status) return status;

    // The mapper now exposes these host backings to live guest execution. Transfer
    // ownership before any subsequent container operation that could allocate or fail.
    for (auto& memory : newMemories) {
        state.memories.push_back(std::move(memory));
    }
    state.persistentMemory->insert(
        state.persistentMemory->end(), pendingRegions.begin(), pendingRegions.end());
    if (bridgeRegion.size > previousBridgeMappedBytes) {
        state.bridgeMappedBytes = bridgeRegion.size;
    }

    state.guestExports = std::move(context.guestExports);
    const size_t firstNewImage = state.images.size();
    for (auto& image : newImages) {
        state.loadedPaths.insert(image.plan.path);
        state.images.push_back(std::move(image));
    }

    const size_t endNewImage = state.images.size();
    for (size_t index = firstNewImage; index < endNewImage; ++index) {
        auto& guest = state.images[index];
        if (detail::initializationTraceEnabled()) {
            std::fprintf(stderr, "[MosaicImage] path=%s base=0x%llx size=0x%llx\n",
                         guest.plan.path.c_str(),
                         static_cast<unsigned long long>(guest.image.loadAddress()),
                         static_cast<unsigned long long>(guest.image.virtualSpanSize()));
            std::fprintf(stderr, "[MosaicImageStage] path=%s stage=unwind\n",
                         guest.plan.path.c_str());
        }
        if (state.registerUnwind) {
            status = state.registerUnwind(guest.image);
            if (!status) return status;
        }
        if (detail::initializationTraceEnabled()) {
            std::fprintf(stderr, "[MosaicImageStage] path=%s stage=objc\n",
                         guest.plan.path.c_str());
        }
        status = objc::registerImage(guest.image, guest.objectiveC);
        if (!status) {
            return core::Status::error(
                status.code, guest.plan.path + ": " + status.message);
        }
        if (state.notifyImageAdded) {
            if (detail::initializationTraceEnabled()) {
                std::fprintf(stderr, "[MosaicImageStage] path=%s stage=notify\n",
                             guest.plan.path.c_str());
            }
            status = state.notifyImageAdded(guest.image);
            if (!status) {
                return core::Status::error(
                    status.code, guest.plan.path + ": " + status.message);
            }
        }
        if (state.runInitializers) {
            if (detail::initializationTraceEnabled()) {
                std::fprintf(stderr, "[MosaicImageStage] path=%s stage=init\n",
                             guest.plan.path.c_str());
            }
            status = state.runInitializers(guest.image, guest.plan.path);
            if (!status) {
                return core::Status::error(
                    status.code, guest.plan.path + ": " + status.message);
            }
        }
        if (state.registerTerminators) {
            status = state.registerTerminators(guest.image);
            if (!status) return status;
        }
    }

    for (auto& [installName, library] : context.libraries) {
        (void)installName;
        state.retainedRuntimeObjects.push_back(std::move(library));
    }
    handle = retainHandle(state, rootPath);
    if (allowExecutableRoot && executableEntryPoint != nullptr) {
        if (rootExecutableEntryPoint == 0)
            return dynamicError("dynamic executable entry point was not materialized");
        *executableEntryPoint = rootExecutableEntryPoint;
    }
    return core::Status::ok();
}

core::Status ApplicationRuntime::resolveDynamicGuestSymbol(
    detail::DynamicGuestExecutionState& state,
    exec::AArch64GuestServiceCallFrame& frame, uint64_t handle,
    std::string_view symbol, uint64_t& address) const {
    std::lock_guard lock(state.mutex);
    address = 0;
    auto status = synchronizeDynamicGuestMapper(state, frame);
    if (!status) return status;
    // Darwin's dlsym accepts RTLD_DEFAULT (-2), RTLD_NEXT (-1), RTLD_SELF (-3)
    // and RTLD_MAIN_ONLY (-5), all of which search the global image scope
    // rather than a dlopen handle. Swift's runtime uses RTLD_DEFAULT to bind
    // protocol conformance symbols exported by Swift overlays.
    const bool globalLookup =
        handle == static_cast<uint64_t>(-1) ||
        handle == static_cast<uint64_t>(-2) ||
        handle == static_cast<uint64_t>(-3) ||
        handle == static_cast<uint64_t>(-5);
    const auto lookupExport = [&](const std::unordered_map<std::string, uint64_t>& exports,
                                  uint64_t& out) -> bool {
        if (const auto direct = exports.find(std::string(symbol));
            direct != exports.end()) {
            out = direct->second;
            return true;
        }
        if (!symbol.empty() && symbol.front() != '_') {
            const std::string machoName = "_" + std::string(symbol);
            if (const auto normalized = exports.find(machoName);
                normalized != exports.end()) {
                out = normalized->second;
                return true;
            }
        }
        return false;
    };
    if (globalLookup) {
        for (const auto& [imagePath, exports] : state.guestExports) {
            (void)imagePath;
            if (lookupExport(exports, address)) {
                return core::Status::ok();
            }
        }
        return core::Status::error(core::StatusCode::NotFound,
                                   "dynamic guest symbol was not found: " +
                                       std::string(symbol));
    }
    if (const auto provider = state.providerHandles.find(handle);
        provider != state.providerHandles.end()) {
        std::vector<DependencyPlan> dependencies(1);
        dependencies[0].installName = provider->second.installName;
        dependencies[0].targetInstallName = provider->second.targetInstallName;
        dependencies[0].disposition = provider->second.disposition;
        SymbolResolverContext context;
        context.translatedBridge = state.bridge;
        context.platformSystemProviderState = state.platformSystemProviderState.lock();
        auto resolver = makeSymbolResolver(
            "@dlsym:" + provider->second.targetInstallName, dependencies, context);
        const auto tryLookup = [&](std::string_view name) -> std::optional<uint64_t> {
            loader::ImportedSymbol imported;
            imported.name = std::string(name);
            imported.libraryOrdinal = 1;
            return resolver(imported);
        };
        auto resolved = tryLookup(symbol);
        if (!resolved && (symbol.empty() || symbol.front() != '_')) {
            std::string machoName;
            machoName.reserve(symbol.size() + 1);
            machoName.push_back('_');
            machoName.append(symbol);
            resolved = tryLookup(machoName);
        }
        if (context.bridgeFailure.has_value()) return *context.bridgeFailure;
        if (resolved.has_value()) {
            address = *resolved;
            return core::Status::ok();
        }
        return core::Status::error(core::StatusCode::NotFound,
                                   "dynamic guest symbol was not found: " +
                                       std::string(symbol));
    }
    const auto path = state.pathsByHandle.find(handle);
    if (path == state.pathsByHandle.end()) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "dlsym received an unknown guest image handle");
    }
    const auto exports = state.guestExports.find(path->second);
    if (exports == state.guestExports.end()) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "dynamic guest image has no export table");
    }
    if (lookupExport(exports->second, address)) {
        return core::Status::ok();
    }
    return core::Status::error(core::StatusCode::NotFound,
                               "dynamic guest symbol was not found: " +
                                   std::string(symbol));
}

core::Status ApplicationRuntime::closeDynamicGuestImage(
    detail::DynamicGuestExecutionState& state, uint64_t handle) const {
    std::lock_guard lock(state.mutex);
    const auto references = state.handleReferences.find(handle);
    if (references == state.handleReferences.end()) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "dlclose received an unknown guest image handle");
    }
    if (references->second > 1U) {
        --references->second;
        return core::Status::ok();
    }
    const auto path = state.pathsByHandle.find(handle);
    if (path != state.pathsByHandle.end()) {
        state.handlesByPath.erase(path->second);
        state.pathsByHandle.erase(path);
    }
    state.handleReferences.erase(references);
    state.providerHandles.erase(handle);
    return core::Status::ok();
}

}  // namespace mosaic::runtime
