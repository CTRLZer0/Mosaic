/*
 * Mosaic — host-side ARM32 application runner.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <Legacy32ApplicationRunner.h>

#include <AOT32Executor.h>
#include <AOT32Image.h>
#include <AOT32MemoryArena.h>
#include <AOT32NativeInvoker.h>
#include <AOT32SeedDiscovery.h>
#include <AppleObjC32HostRuntime.h>
#include <CAbi32Catalog.h>
#include <Darwin32ProcessBootstrap.h>
#include <Darwin32Syscall.h>
#include <Dyld32ImageSetLoader.h>
#include <DynarmicA32Backend.h>
#include <ImageLoader.h>
#include <Legacy32PlatformRuntime.h>
#include <Legacy32DependencyPlanner.h>
#include <mosaic/vfs/VirtualFileSystem.h>

#include "host/Legacy32HostServices.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <fstream>
#include <memory>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace mosaic::legacy32 {
namespace {

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidArgument, message);
}

bool pathWithin(std::string_view path, std::string_view root) {
    if (!path.starts_with(root))
        return false;
    return path.size() == root.size() || (path.size() > root.size() && path[root.size()] == '/');
}

core::Status makeLocator(const Legacy32ApplicationRunConfig& config, Dyld32ImageLocator& locator) {
    if (config.guestBundlePath.empty() || config.guestBundlePath.front() != '/') {
        return invalid("Legacy32 guest bundle path must be absolute");
    }
    if (!pathWithin(config.guestExecutablePath, config.guestBundlePath)) {
        return invalid("Legacy32 guest executable is outside its bundle");
    }

    locator = [sourceRoot = std::filesystem::path(config.sourceBundlePath),
               guestRoot = config.guestBundlePath](std::string_view guestPath,
                                                   std::string& sourcePath) {
        sourcePath.clear();
        if (!pathWithin(guestPath, guestRoot)) {
            return core::Status::error(core::StatusCode::NotFound,
                                       "guest image is outside the staged application bundle");
        }
        std::string_view relative = guestPath.substr(guestRoot.size());
        if (!relative.empty() && relative.front() == '/')
            relative.remove_prefix(1);
        std::filesystem::path candidate = sourceRoot / std::string(relative);
        std::error_code error;
        if (!std::filesystem::is_regular_file(candidate, error) || error) {
            return core::Status::error(core::StatusCode::NotFound,
                                       "guest dependency is not staged in the application bundle");
        }
        sourcePath = candidate.lexically_normal().string();
        return core::Status::ok();
    };
    return core::Status::ok();
}

core::Status initialStateFor(const Dyld32LoadedImageSet& loaded, Arm32State& state) {
    if (loaded.initialThreadState.has_value()) {
        state = *loaded.initialThreadState;
        return core::Status::ok();
    }
    if (loaded.images.empty()) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Legacy32 image set has no main image");
    }
    const auto& image = loaded.images.front().image;
    const auto found = std::find_if(image.functionStarts.begin(), image.functionStarts.end(),
                                    [&](const loader::FunctionStartInfo& function) {
                                        return function.address == loaded.entryAddress;
                                    });
    if (found == image.functionStarts.end()) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Legacy32 cannot prove ARM/Thumb mode at the guest entry point");
    }
    state = {};
    state.pc = loaded.entryAddress;
    state.setThumb(found->thumb);
    return core::Status::ok();
}

core::Status collectModuleInitializers(const GuestAddressSpace& memory,
                                       const Dyld32LoadedImageSet& loaded,
                                       std::vector<uint32_t>& targets) {
    targets.clear();
    if (loaded.images.size() != loaded.graph.nodes.size() ||
        loaded.layouts.size() != loaded.graph.nodes.size()) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Legacy32 image graph/layout cardinality is inconsistent");
    }

    std::vector<uint8_t> marks(loaded.graph.nodes.size(), 0U);
    std::vector<size_t> order;
    order.reserve(loaded.graph.nodes.size());
    std::function<core::Status(size_t)> visit = [&](size_t nodeIndex) -> core::Status {
        if (nodeIndex >= loaded.graph.nodes.size()) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Legacy32 dependency edge targets an invalid initializer node");
        }
        if (marks[nodeIndex] == 2U) return core::Status::ok();
        if (marks[nodeIndex] == 1U) return core::Status::ok(); // dyld cycle: initialize once.
        marks[nodeIndex] = 1U;
        for (const auto& dependency : loaded.graph.nodes[nodeIndex].dependencies) {
            if (dependency.platform || dependency.missingWeak ||
                dependency.targetNode == std::numeric_limits<size_t>::max()) continue;
            auto status = visit(dependency.targetNode);
            if (!status) return status;
        }
        marks[nodeIndex] = 2U;
        order.push_back(nodeIndex);
        return core::Status::ok();
    };

    auto status = visit(loaded.graph.mainNode);
    if (!status) return status;
    for (size_t nodeIndex = 0; nodeIndex < loaded.graph.nodes.size(); ++nodeIndex) {
        if (marks[nodeIndex] == 0U) {
            status = visit(nodeIndex);
            if (!status) return status;
        }
    }

    std::vector<AOT32BlockKey> seeds;
    for (const size_t nodeIndex : order) {
        seeds.clear();
        status = AOT32SeedDiscovery::appendModuleInitializers(
            memory, loaded.images[nodeIndex].image, loaded.layouts[nodeIndex].slide, seeds);
        if (!status) return status;
        if (seeds.size() > std::numeric_limits<size_t>::max() - targets.size()) {
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "Legacy32 module initializer target count overflows");
        }
        targets.reserve(targets.size() + seeds.size());
        for (const auto& seed : seeds) {
            targets.push_back(seed.guestPC |
                (seed.mode == AOT32BlockMode::Thumb ? uint32_t{1U} : uint32_t{0U}));
        }
    }
    return core::Status::ok();
}

constexpr std::uint64_t kMaximumObjectiveCAbiCatalogBytes = 4ULL * 1024ULL * 1024ULL;
constexpr std::uint64_t kMaximumCAbiCatalogBytes = 8ULL * 1024ULL * 1024ULL;

core::Status readBoundedCatalog(std::string_view path, std::uint64_t limit, std::string& text,
                                std::string_view label) {
    text.clear();
    std::ifstream stream(std::string(path), std::ios::binary | std::ios::ate);
    if (!stream) {
        return core::Status::error(core::StatusCode::NotFound,
                                   std::string(label) + " could not be opened");
    }
    const std::streamoff end = stream.tellg();
    if (end <= 0 || static_cast<std::uint64_t>(end) > limit) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   std::string(label) + " size is invalid");
    }
    text.assign(static_cast<std::size_t>(end), '\0');
    stream.seekg(0);
    if (!stream.read(text.data(), static_cast<std::streamsize>(text.size()))) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   std::string(label) + " is truncated");
    }
    return core::Status::ok();
}

core::Status loadCAbiCatalog(std::string_view path, CAbi32Catalog& catalog) {
    if (path.empty())
        return core::Status::ok();
    std::string text;
    auto status =
        readBoundedCatalog(path, kMaximumCAbiCatalogBytes, text, "Legacy32 C ABI catalog");
    if (!status)
        return status;
    return catalog.loadText(text);
}

core::Status mergeObjectiveCAbiCatalog(std::string_view path, ObjC32ABICatalog& catalog) {
    if (path.empty())
        return core::Status::ok();
    std::ifstream stream(std::string(path), std::ios::binary | std::ios::ate);
    if (!stream) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "Legacy32 Objective-C ABI catalog could not be opened");
    }
    const std::streamoff end = stream.tellg();
    if (end <= 0 || static_cast<std::uint64_t>(end) > kMaximumObjectiveCAbiCatalogBytes) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "Legacy32 Objective-C ABI catalog size is invalid");
    }
    std::string text(static_cast<std::size_t>(end), '\0');
    stream.seekg(0);
    if (!stream.read(text.data(), static_cast<std::streamsize>(text.size()))) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Legacy32 Objective-C ABI catalog is truncated");
    }
    return catalog.loadText(text);
}

std::unique_ptr<ObjC32HostRuntime> makeHostObjCRuntime() {
#if defined(__APPLE__)
    return makeAppleObjC32HostRuntime();
#else
    return {};
#endif
}

} // namespace

core::Status Legacy32ApplicationRunner::run(const Legacy32ApplicationRunConfig& config,
                                            Legacy32ApplicationRunResult& result) {
    result = {};
    if (config.aotArtifactPath.empty() && !DynarmicA32Backend::available()) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Legacy32 Dynarmic A32 backend is unavailable");
    }
    if (config.sourceBundlePath.empty() || config.sourceExecutablePath.empty() ||
        config.guestExecutablePath.empty()) {
        return invalid("Legacy32 runner requires source and guest application paths");
    }

    Dyld32ImageLocator locator;
    auto status = makeLocator(config, locator);
    if (!status)
        return status;

    GuestAddressSpace preparationMemory;
    Dyld32LoadedImageSet loaded;
    Dyld32ImageSetConfig imageSetConfig;
    CAbi32Catalog cAbiCatalog;
    status = loadCAbiCatalog(config.cAbiCatalogPath, cAbiCatalog);
    if (!status)
        return status;

    Legacy32DependencyPlan dependencyPlan;
    Legacy32DependencyPlanConfig dependencyConfig;
    dependencyConfig.cacheDirectory = config.dependencyCacheDirectory;
    dependencyConfig.rapidTypeAnalysis = true;
    dependencyConfig.supportedSymbols.reserve(cAbiCatalog.records().size());
    for (const auto& record : cAbiCatalog.records())
        dependencyConfig.supportedSymbols.push_back(record.symbol);
    status = Legacy32DependencyPlanner::build(config.sourceExecutablePath, dependencyConfig,
                                               dependencyPlan);
    if (status) {
        result.dependencyImageCount = dependencyPlan.inspection.images.size();
        result.dependencyBlockerCount = dependencyPlan.blockers.size();
        result.dependencyStateCacheHit = dependencyPlan.stateCacheHit;
        if (const char* trace = std::getenv("MOSAIC_LEGACY32_TRACE");
            trace != nullptr && trace[0] != '\0' && trace[0] != '0') {
            std::fprintf(stderr,
                         "[legacy32-deps] images=%zu blockers=%zu state=%s summary-hits=%zu "
                         "state-hits=%zu fingerprint-metadata-hits=%zu\n",
                         result.dependencyImageCount, result.dependencyBlockerCount,
                         result.dependencyStateCacheHit ? "cache-hit" : "rebuilt",
                         dependencyPlan.cacheStats.hits, dependencyPlan.cacheStats.stateHits,
                         dependencyPlan.cacheStats.fingerprintMetadataHits);
        }
    } else {
        // Dependency intelligence is an optimization/diagnostic preflight. The
        // authoritative dyld preparation path below remains capable of running
        // guests if a newer Toolchain backend rejects an otherwise supported
        // historical image. Preserve the diagnostic instead of regressing launch.
        result.diagnostic = std::string("dependency preflight: ") + status.message;
    }
    status = core::Status::ok();
    for (const auto& record : cAbiCatalog.records()) {
        imageSetConfig.platformImportKinds.emplace(
            record.symbol, record.kind == CAbi32SymbolKind::Data ? Dyld32PlatformImportKind::Data
                                                                 : Dyld32PlatformImportKind::Token);
    }
    imageSetConfig.additionalRoots.reserve(config.preloadedGuestImages.size());
    for (const auto& image : config.preloadedGuestImages) {
        if (image.sourcePath.empty() || image.guestPath.empty())
            return invalid("Legacy32 preloaded guest image is incomplete");
        imageSetConfig.additionalRoots.push_back({image.sourcePath, image.guestPath});
    }
    status = Dyld32ImageSetLoader::load(config.sourceExecutablePath, config.guestExecutablePath,
                                        locator, preparationMemory, imageSetConfig, loaded);
    if (!status)
        return status;

    Arm32State state;
    status = initialStateFor(loaded, state);
    if (!status)
        return status;

    ImageLoader stackLoader(preparationMemory);
    InitialStack stack;
    status = stackLoader.reserveStack(8U * 1024U * 1024U, stack);
    if (!status)
        return status;

    Darwin32ProcessArguments processArguments;
    processArguments.executablePath = config.guestExecutablePath;
    processArguments.arguments = config.arguments;
    processArguments.environment = config.environment;
    Darwin32BootstrapLayout bootstrap;
    status = Darwin32ProcessBootstrap::buildInitialStack(preparationMemory, stack, processArguments,
                                                         bootstrap);
    if (!status)
        return status;
    state.sp = bootstrap.stackPointer;
    if (loaded.graph.mainNode >= loaded.graph.nodes.size())
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Legacy32 dependency graph has no valid main node");
    const auto& mainImage = loaded.graph.nodes[loaded.graph.mainNode].image;
    if (mainImage.entryPointStackSize.has_value()) {
        // LC_MAIN is called by dyld as a C entry point. Unlike LC_UNIXTHREAD,
        // argc/argv/envp/apple therefore belong in AAPCS32 argument registers.
        state.r[0] = bootstrap.argc;
        state.r[1] = bootstrap.argvAddress;
        state.r[2] = bootstrap.envpAddress;
        state.r[3] = bootstrap.appleAddress;
    }

    std::vector<uint32_t> moduleInitializers;
    status = collectModuleInitializers(preparationMemory, loaded, moduleInitializers);
    if (!status)
        return status;

    ObjC32ABICatalog objcCatalog;
    status = buildLegacy32ObjCCatalog(preparationMemory, loaded, objcCatalog);
    if (!status)
        return status;
    status = mergeObjectiveCAbiCatalog(config.objectiveCAbiCatalogPath, objcCatalog);
    if (!status)
        return status;
    result.objectiveCMethodCount = objcCatalog.size();
    result.cAbiSymbolCount = cAbiCatalog.size();

    AOT32MemoryArena memory;
    status = memory.populate(preparationMemory);
    if (!status)
        return status;

    vfs::VirtualFileSystem vfs;
    vfs.mount(config.guestBundlePath, config.sourceBundlePath);

    // Legacy iOS applications expect a writable per-application home hierarchy,
    // not just /tmp. Keep every guest-visible writable path inside one private
    // host sandbox and expose the two common historical home aliases to the same
    // tree so Foundation and hard-coded /var/mobile paths stay coherent.
    std::string containerKey = config.applicationIdentifier;
    if (containerKey.empty())
        containerKey = std::filesystem::path(config.guestBundlePath).filename().string();
    for (char& character : containerKey) {
        const auto byte = static_cast<unsigned char>(character);
        if (!std::isalnum(byte) && character != '.' && character != '-' && character != '_')
            character = '_';
    }
    if (containerKey.empty())
        containerKey = "anonymous";
    const std::filesystem::path scratch =
        std::filesystem::temp_directory_path() / "MosaicLegacy32" / "containers" / containerKey;
    const std::filesystem::path home = scratch / "home";
    const std::filesystem::path temp = home / "tmp";
    const std::array<std::filesystem::path, 5> writableDirectories{
        home / "Documents", home / "Library", home / "Library" / "Caches",
        home / "Library" / "Preferences", temp};
    std::error_code scratchError;
    for (const auto& directory : writableDirectories) {
        std::filesystem::create_directories(directory, scratchError);
        if (scratchError) {
            return core::Status::error(
                core::StatusCode::InternalError,
                "Legacy32 could not create its writable application sandbox");
        }
    }
    status = host::restrictDirectoryToCurrentUser(scratch);
    if (!status)
        return status;
    vfs.mount("/Users/mosaic", home.string());
    vfs.mount("/var/mobile", home.string());
    vfs.mount("/tmp", temp.string());

    Darwin32SyscallDispatcher syscalls(memory, vfs);
    Legacy32PlatformRuntime platformRuntime(loaded.platformImports, memory, makeHostObjCRuntime(),
                                            std::move(objcCatalog), &syscalls,
                                            std::move(cAbiCatalog), config.guestBundlePath,
                                            config.mainStoryboardName);
    status = platformRuntime.initializePlatformData();
    if (!status)
        return status;
    // The process entry is not called by guest code, so the incoming LR has no
    // valid return target. A dedicated runtime continuation turns a normal
    // main() return into process termination and is preserved across initializers.
    platformRuntime.installProcessEntryReturn(state);
    const std::array<uint32_t, 4> initializerArguments{
        bootstrap.argc, bootstrap.argvAddress, bootstrap.envpAddress, bootstrap.appleAddress};
    status = platformRuntime.beginModuleInitializers(state, moduleInitializers, initializerArguments);
    if (!status)
        return status;

    if (!config.aotArtifactPath.empty()) {
        AOT32Artifact artifact;
        status = AOT32Image::read(config.aotArtifactPath, artifact);
        if (!status) return status;
        if (artifact.header.sourceArchitecture != static_cast<uint32_t>(mainImage.architecture)) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "AOT32 artifact architecture does not match the main guest image");
        }
        if (artifact.header.guestEntryPoint != loaded.entryAddress) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "AOT32 artifact entry point does not match the prepared guest image");
        }
        const uint64_t preferredBase = loaded.images[loaded.graph.mainNode].preferredBaseAddress;
        if (artifact.header.guestPreferredBase != preferredBase) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "AOT32 artifact preferred base does not match the prepared guest image");
        }

        AOT32NativeInvoker invoker(memory);
        status = invoker.load(config.aotArtifactPath, artifact);
        if (!status) return status;
        AOT32ExecuteConfig executeConfig;
        executeConfig.startAtStatePC = true;
        executeConfig.externalRuntime = &platformRuntime;
        AOT32ExecuteResult execution;
        status = AOT32Executor::run(artifact, state, invoker, syscalls, executeConfig, execution);
        result.exited = execution.exited;
        result.exitCode = execution.exitCode;
        result.finalPC = execution.finalPC;
        result.aotRuntimeBoundaries = execution.runtimeBoundaries;
        result.usedAOT = true;
        if (!status) result.diagnostic = status.message;
    } else {
        DynarmicA32RunConfig runConfig;
        runConfig.tickBudget = config.tickBudget;
        runConfig.externalRuntime = &platformRuntime;
        DynarmicA32RunResult execution;
        status = DynarmicA32Backend::run(state, memory, syscalls, runConfig, execution);
        result.exited = execution.exited;
        result.exitCode = execution.exitCode;
        result.finalPC = execution.finalPC;
        result.ticksExecuted = execution.ticksExecuted;
        result.diagnostic = execution.diagnostic;
    }

    result.loadedImageCount = loaded.images.size();
    result.platformImportCount = loaded.platformImports.entries().size();
    return status;
}

} // namespace mosaic::legacy32
