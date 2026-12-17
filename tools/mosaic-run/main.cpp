#include <cstdlib>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <optional>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

namespace mosaic::exec {
void dumpRecentHostCallServices();
}

namespace {

void writeCrashText(const char* text, int length) {
    if (length <= 0) return;
    DWORD written = 0;
    WriteFile(GetStdHandle(STD_ERROR_HANDLE), text, static_cast<DWORD>(length),
              &written, nullptr);
}

LONG CALLBACK traceVectoredException(EXCEPTION_POINTERS* info) {
    const auto* record = info != nullptr ? info->ExceptionRecord : nullptr;
    if (record == nullptr ||
        (record->ExceptionCode != 0xC0000005UL &&
         record->ExceptionCode != 0xC00000FDUL &&
         record->ExceptionCode != 0xC0000409UL &&
         record->ExceptionCode != 0xE06D7363UL)) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    char line[512]{};
    int length = std::snprintf(
        line, sizeof(line),
        "\n[MosaicCrash] code=0x%08lx address=%p fault=%p rip=%p rsp=%p\n",
        record->ExceptionCode, record->ExceptionAddress,
        record->NumberParameters >= 2
            ? reinterpret_cast<void*>(record->ExceptionInformation[1])
            : nullptr,
        info->ContextRecord != nullptr
            ? reinterpret_cast<void*>(info->ContextRecord->Rip)
            : nullptr,
        info->ContextRecord != nullptr
            ? reinterpret_cast<void*>(info->ContextRecord->Rsp)
            : nullptr);
    writeCrashText(line, length);
    if (info->ContextRecord != nullptr) {
        const auto& context = *info->ContextRecord;
        length = std::snprintf(
            line, sizeof(line),
            "[MosaicCrash] rax=%p rbx=%p rcx=%p rdx=%p rsi=%p rdi=%p\n"
            "[MosaicCrash] r8=%p r9=%p r10=%p r11=%p r12=%p r13=%p r14=%p r15=%p\n",
            reinterpret_cast<void*>(context.Rax),
            reinterpret_cast<void*>(context.Rbx),
            reinterpret_cast<void*>(context.Rcx),
            reinterpret_cast<void*>(context.Rdx),
            reinterpret_cast<void*>(context.Rsi),
            reinterpret_cast<void*>(context.Rdi),
            reinterpret_cast<void*>(context.R8),
            reinterpret_cast<void*>(context.R9),
            reinterpret_cast<void*>(context.R10),
            reinterpret_cast<void*>(context.R11),
            reinterpret_cast<void*>(context.R12),
            reinterpret_cast<void*>(context.R13),
            reinterpret_cast<void*>(context.R14),
            reinterpret_cast<void*>(context.R15));
        writeCrashText(line, length);
    }
    if (info->ContextRecord != nullptr) {
        const uint64_t rsp = info->ContextRecord->Rsp;
        for (size_t index = 0; index < 64; ++index) {
            const uint64_t slot = rsp + index * 8U;
            MEMORY_BASIC_INFORMATION slotInfo{};
            if (VirtualQuery(reinterpret_cast<const void*>(slot), &slotInfo,
                             sizeof(slotInfo)) == 0 ||
                slotInfo.State != MEM_COMMIT ||
                (slotInfo.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0) {
                break;
            }
            uint64_t value = 0;
            std::memcpy(&value, reinterpret_cast<const void*>(slot),
                        sizeof(value));
            HMODULE slotModule = nullptr;
            char slotPath[MAX_PATH]{};
            if (GetModuleHandleExA(
                    GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                        GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                    reinterpret_cast<LPCSTR>(value), &slotModule) != 0 &&
                slotModule != nullptr &&
                GetModuleFileNameA(slotModule, slotPath, MAX_PATH) != 0) {
                length = std::snprintf(
                    line, sizeof(line),
                    "[MosaicStack] %02zu 0x%llx %s+0x%llx\n", index,
                    static_cast<unsigned long long>(value), slotPath,
                    static_cast<unsigned long long>(
                        value - reinterpret_cast<uint64_t>(slotModule)));
            } else {
                length = std::snprintf(
                    line, sizeof(line), "[MosaicStack] %02zu 0x%llx\n", index,
                    static_cast<unsigned long long>(value));
            }
            writeCrashText(line, length);
        }
    }
    void* frames[96]{};
    const USHORT count = CaptureStackBackTrace(0, 96, frames, nullptr);
    for (USHORT index = 0; index < count; ++index) {
        HMODULE module = nullptr;
        char path[MAX_PATH]{};
        const auto address = reinterpret_cast<uint64_t>(frames[index]);
        if (GetModuleHandleExA(
                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                    GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCSTR>(frames[index]), &module) != 0 &&
            GetModuleFileNameA(module, path, MAX_PATH) != 0) {
            length = std::snprintf(
                line, sizeof(line), "[MosaicCrash] #%02u %s+0x%llx\n", index,
                path, static_cast<unsigned long long>(
                          address - reinterpret_cast<uint64_t>(module)));
        } else {
            length = std::snprintf(line, sizeof(line),
                                   "[MosaicCrash] #%02u 0x%llx\n", index,
                                   static_cast<unsigned long long>(address));
        }
        writeCrashText(line, length);
    }
    if (std::getenv("MOSAIC_TRACE_SERVICES_RECENT") != nullptr) {
        mosaic::exec::dumpRecentHostCallServices();
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

}  // namespace
#endif

#include <mosaic/aot/AOTExecutionProvider.h>
#include <mosaic/runtime/ApplicationRuntime.h>

#if defined(MOSAIC_RUN_LEGACY32)
#include <AOT32ArtifactCache.h>
#include <AOT32Compiler.h>
#include <AOT32ExecutionABI.h>
#include <CAbi32Catalog.h>
#include <Dyld32DependencyGraph.h>
#include <Dyld32ImageSetLoader.h>
#include <Legacy32ApplicationRunner.h>
#include <Legacy32GuestImageLocator.h>
#include <mosaic/platform/Crypto.h>
#include <mosaic/loader/MachO32Inspector.h>
#include <mosaic/process/ApplicationBundle.h>
#include <mosaic/appkit/UIKitPresenter.h>
#endif

namespace {

std::string_view architectureName(mosaic::loader::Architecture architecture) {
    switch (architecture) {
        case mosaic::loader::Architecture::Armv7:
            return "armv7";
        case mosaic::loader::Architecture::Armv7s:
            return "armv7s";
        case mosaic::loader::Architecture::Arm64:
            return "arm64";
        case mosaic::loader::Architecture::Arm64e:
            return "arm64e";
        case mosaic::loader::Architecture::X86_64:
            return "x86_64";
    }
    return "unknown";
}

std::string_view dispositionName(mosaic::runtime::DependencyDisposition disposition) {
    switch (disposition) {
        case mosaic::runtime::DependencyDisposition::HostForward:
            return "forward";
        case mosaic::runtime::DependencyDisposition::CompatibilityLayer:
            return "compat";
        case mosaic::runtime::DependencyDisposition::GuestImage:
            return "guest";
        case mosaic::runtime::DependencyDisposition::WeakMissing:
            return "weak-missing";
        case mosaic::runtime::DependencyDisposition::Unresolved:
            return "unresolved";
    }
    return "unresolved";
}

std::string_view fixupEncodingName(mosaic::loader::FixupEncoding encoding) {
    switch (encoding) {
        case mosaic::loader::FixupEncoding::None:
            return "none";
        case mosaic::loader::FixupEncoding::Chained:
            return "chained";
        case mosaic::loader::FixupEncoding::LegacyDyldInfo:
            return "legacy-dyld-info";
        case mosaic::loader::FixupEncoding::SharedCacheImports:
            return "shared-cache-imports";
    }
    return "unknown";
}

#if defined(MOSAIC_RUN_LEGACY32)
mosaic::core::Status readAOTIdentityBytes(const std::string& sourcePath,
                                          const mosaic::loader::ImageInfo& image,
                                          std::vector<uint8_t>& bytes) {
    bytes.clear();
    std::error_code error;
    const uint64_t fileSize = std::filesystem::file_size(sourcePath, error);
    if (error || image.sliceOffset > fileSize) {
        return mosaic::core::Status::error(mosaic::core::StatusCode::InvalidFormat,
                                           "unable to size ARM32 image for AOT cache");
    }
    const uint64_t sliceSize = image.sliceSize != 0U ? image.sliceSize : fileSize - image.sliceOffset;
    if (sliceSize == 0U || sliceSize > fileSize - image.sliceOffset ||
        sliceSize > std::numeric_limits<size_t>::max() ||
        sliceSize > static_cast<uint64_t>(std::numeric_limits<std::streamsize>::max())) {
        return mosaic::core::Status::error(mosaic::core::StatusCode::InvalidFormat,
                                           "ARM32 image slice size is invalid for AOT cache");
    }
    std::ifstream stream(sourcePath, std::ios::binary);
    if (!stream || !stream.seekg(static_cast<std::streamoff>(image.sliceOffset))) {
        return mosaic::core::Status::error(mosaic::core::StatusCode::NotFound,
                                           "unable to open ARM32 image for AOT cache");
    }
    bytes.resize(static_cast<size_t>(sliceSize));
    if (!stream.read(reinterpret_cast<char*>(bytes.data()),
                     static_cast<std::streamsize>(bytes.size()))) {
        return mosaic::core::Status::error(mosaic::core::StatusCode::InvalidFormat,
                                           "unable to read complete ARM32 image slice");
    }
    return mosaic::core::Status::ok();
}

mosaic::core::Status appendGraphIdentity(const mosaic::legacy32::Dyld32DependencyGraph& graph,
                                         size_t graphOrdinal,
                                         std::string& material) {
    std::vector<uint8_t> slice;
    for (size_t nodeIndex = 0; nodeIndex < graph.nodes.size(); ++nodeIndex) {
        const auto& node = graph.nodes[nodeIndex];
        auto status = readAOTIdentityBytes(node.sourcePath, node.image, slice);
        if (!status) return status;
        material += "graph=" + std::to_string(graphOrdinal) + ";node=" +
                    std::to_string(nodeIndex) + ";guest=" + node.guestPath +
                    ";offset=" + std::to_string(node.image.sliceOffset) +
                    ";size=" + std::to_string(node.image.sliceSize) +
                    ";sha256=" + mosaic::platform::sha256Hex(slice) + "\n";
    }
    return mosaic::core::Status::ok();
}

mosaic::core::Status prepareAutomaticAOT32(
    const mosaic::process::ApplicationInfo& application,
    const mosaic::loader::ImageInfo& image,
    std::string_view guestBundlePath,
    std::string_view guestExecutablePath,
    std::string_view guestSystemRoot,
    std::string_view cAbiCatalogPath,
    const std::vector<std::string>& preloadGuestImages,
    std::string& artifactPath,
    bool& cacheHit) {
    cacheHit = false;
    artifactPath.clear();

    mosaic::legacy32::Dyld32ImageLocator locator;
    mosaic::legacy32::Legacy32GuestImageLocatorConfig locatorConfig;
    locatorConfig.sourceBundlePath = application.bundlePath;
    locatorConfig.guestBundlePath = std::string(guestBundlePath);
    locatorConfig.guestSystemRoot = std::string(guestSystemRoot);
    auto locatorStatus =
        mosaic::legacy32::makeLegacy32GuestImageLocator(locatorConfig, locator);
    if (!locatorStatus)
        return locatorStatus;

    mosaic::legacy32::Dyld32ImageSetConfig imageSetConfig;
    for (const std::string& spec : preloadGuestImages) {
        const size_t separator = spec.find('=');
        if (separator == std::string::npos || separator == 0U || separator + 1U >= spec.size()) {
            return mosaic::core::Status::error(
                mosaic::core::StatusCode::InvalidArgument,
                "--preload-guest-image expects SOURCE=GUEST");
        }
        imageSetConfig.additionalRoots.push_back(
            {spec.substr(0U, separator), spec.substr(separator + 1U)});
    }

    std::string cAbiText;
    if (!cAbiCatalogPath.empty()) {
        std::ifstream stream(std::string(cAbiCatalogPath), std::ios::binary | std::ios::ate);
        if (!stream) {
            return mosaic::core::Status::error(mosaic::core::StatusCode::NotFound,
                                               "C ABI catalog could not be opened for AOT auto");
        }
        const std::streamoff end = stream.tellg();
        constexpr std::streamoff kMaxCatalog = 8LL * 1024LL * 1024LL;
        if (end <= 0 || end > kMaxCatalog) {
            return mosaic::core::Status::error(mosaic::core::StatusCode::ResourceExhausted,
                                               "C ABI catalog is too large for AOT auto");
        }
        cAbiText.resize(static_cast<size_t>(end));
        stream.seekg(0);
        if (!stream.read(cAbiText.data(), end)) {
            return mosaic::core::Status::error(mosaic::core::StatusCode::InvalidFormat,
                                               "C ABI catalog is truncated for AOT auto");
        }
        mosaic::legacy32::CAbi32Catalog catalog;
        auto status = catalog.loadText(cAbiText);
        if (!status) return status;
        for (const auto& record : catalog.records()) {
            imageSetConfig.platformImportKinds.emplace(
                record.symbol,
                record.kind == mosaic::legacy32::CAbi32SymbolKind::Data
                    ? mosaic::legacy32::Dyld32PlatformImportKind::Data
                    : mosaic::legacy32::Dyld32PlatformImportKind::Token);
        }
    }

    std::string closureMaterial = "mosaic-aot32-imageset-v1\n";
    mosaic::legacy32::Dyld32DependencyGraph mainGraph;
    auto status = mosaic::legacy32::Dyld32DependencyGraphBuilder::build(
        application.executablePath, std::string(guestExecutablePath), locator,
        imageSetConfig.graph, mainGraph);
    if (!status) return status;
    status = appendGraphIdentity(mainGraph, 0U, closureMaterial);
    if (!status) return status;

    for (size_t rootIndex = 0; rootIndex < imageSetConfig.additionalRoots.size(); ++rootIndex) {
        auto graphConfig = imageSetConfig.graph;
        graphConfig.allowDynamicLibraryRoot = true;
        mosaic::legacy32::Dyld32DependencyGraph graph;
        const auto& root = imageSetConfig.additionalRoots[rootIndex];
        status = mosaic::legacy32::Dyld32DependencyGraphBuilder::build(
            root.sourcePath, root.guestPath, locator, graphConfig, graph);
        if (!status) return status;
        status = appendGraphIdentity(graph, rootIndex + 1U, closureMaterial);
        if (!status) return status;
    }
    if (!cAbiText.empty()) {
        const auto bytes = std::span<const uint8_t>(
            reinterpret_cast<const uint8_t*>(cAbiText.data()), cAbiText.size());
        closureMaterial += "cabi=" + mosaic::platform::sha256Hex(bytes) + "\n";
    }
    const auto closureBytes = std::span<const uint8_t>(
        reinterpret_cast<const uint8_t*>(closureMaterial.data()), closureMaterial.size());

    std::error_code fileError;
    const uint64_t mainFileSize = std::filesystem::file_size(application.executablePath, fileError);
    if (fileError || image.sliceOffset > mainFileSize) {
        return mosaic::core::Status::error(mosaic::core::StatusCode::InvalidFormat,
                                           "unable to size ARM32 main image for AOT cache");
    }
    const uint64_t mainSliceSize = image.sliceSize != 0U
        ? image.sliceSize : mainFileSize - image.sliceOffset;

    mosaic::legacy32::AOT32CacheIdentity identity;
    identity.sourceSHA256 = mosaic::platform::sha256Hex(closureBytes);
    identity.sliceOffset = image.sliceOffset;
    identity.sliceSize = mainSliceSize;
    identity.compilerVersion = 1U;
    identity.executionABIVersion = mosaic::legacy32::AOT32ExecutionABI::kVersion;
    identity.compatibilityProfile = "mosaic-aot32-imageset-v1";

    std::string key;
    status = mosaic::legacy32::AOT32ArtifactCache::key(identity, key);
    if (!status) return status;

    std::filesystem::path cacheDirectory;
    if (const char* configured = std::getenv("MOSAIC_AOT32_CACHE");
        configured != nullptr && configured[0] != '\0') {
        cacheDirectory = configured;
    } else if (const char* home = std::getenv("HOME"); home != nullptr && home[0] != '\0') {
        cacheDirectory = std::filesystem::path(home) / "Library/Caches/Mosaic/aot32";
    } else {
        cacheDirectory = std::filesystem::temp_directory_path() / "mosaic-aot32";
    }
    artifactPath = (cacheDirectory / (key + ".mo32")).string();

    mosaic::legacy32::AOT32Artifact cached;
    status = mosaic::legacy32::AOT32ArtifactCache::loadValidated(artifactPath, identity, cached);
    if (status) {
        cacheHit = true;
        return mosaic::core::Status::ok();
    }
    if (status.code != mosaic::core::StatusCode::NotFound) return status;

    mosaic::legacy32::AOT32Artifact artifact;
    mosaic::legacy32::AOT32CompileReport report;
    const mosaic::legacy32::AOT32CompileConfig compileConfig;
    status = mosaic::legacy32::AOT32Compiler::compileImageSet(
        application.executablePath, std::string(guestExecutablePath), locator,
        imageSetConfig, compileConfig, artifact, &report);
    if (!status) return status;

    mosaic::legacy32::AOT32ArtifactManifest manifest;
    manifest.identity = identity;
    manifest.blockCount = artifact.blocks.size();
    manifest.codeSize = artifact.code.size();
    manifest.seedCount = report.totalStaticSeedCount;
    manifest.unsupportedInstructionCount = 0U;
    return mosaic::legacy32::AOT32ArtifactCache::storeAtomic(artifactPath, artifact, manifest);
}

std::optional<int> runLegacy32IfNeeded(std::string_view bundlePath, int argc, char** argv,
                                       int bundleIndex, bool execute, bool initializationProbe,
                                       std::string_view aotImagePath, bool aotAuto,
                                       std::string_view objectiveCAbiCatalogPath,
                                       std::string_view cAbiCatalogPath,
                                       std::string_view guestSystemRoot,
                                       const std::vector<std::string>& preloadGuestImages) {
    if (!execute || initializationProbe) return std::nullopt;

    mosaic::process::ApplicationInfo application;
    auto status = mosaic::process::ApplicationBundle().inspect(std::string(bundlePath), application);
    if (!status) return std::nullopt;

    mosaic::loader::ImageInfo image;
    status = mosaic::loader::MachO32Inspector().inspectImage(application.executablePath, image);
    if (!status || !mosaic::loader::is32BitArchitecture(image.architecture)) return std::nullopt;

    std::filesystem::path bundleName = std::filesystem::path(application.bundlePath).filename();
    if (bundleName.empty())
        bundleName = std::filesystem::path(application.bundlePath).parent_path().filename();
    const std::string guestBundlePath = "/Applications/" + bundleName.string();
    const std::string guestExecutablePath = guestBundlePath + "/" + application.executableName;

    std::string resolvedAotImagePath(aotImagePath);
    bool automaticAotCacheHit = false;
    if (aotAuto) {
        status = prepareAutomaticAOT32(
            application, image, guestBundlePath, guestExecutablePath, guestSystemRoot,
            cAbiCatalogPath, preloadGuestImages, resolvedAotImagePath, automaticAotCacheHit);
        if (!status) {
            std::cerr << "mosaic-run: Legacy32 AOT auto: " << status.message << '\n';
            return 1;
        }
    }

    mosaic::legacy32::Legacy32ApplicationRunConfig config;
    config.applicationIdentifier = application.bundleIdentifier;
    config.sourceBundlePath = application.bundlePath;
    config.sourceExecutablePath = application.executablePath;
    config.guestBundlePath = guestBundlePath;
    config.guestExecutablePath = guestExecutablePath;
    config.guestSystemRoot = std::string(guestSystemRoot);
    config.objectiveCAbiCatalogPath = std::string(objectiveCAbiCatalogPath);
    config.cAbiCatalogPath = std::string(cAbiCatalogPath);
    if (const char* configuredCache = std::getenv("MOSAIC_DEPENDENCY_CACHE");
        configuredCache != nullptr && configuredCache[0] != '\0') {
        config.dependencyCacheDirectory = configuredCache;
    } else if (const char* home = std::getenv("HOME"); home != nullptr && home[0] != '\0') {
        config.dependencyCacheDirectory =
            (std::filesystem::path(home) / "Library/Caches/Mosaic/dependency").string();
    } else {
        config.dependencyCacheDirectory =
            (std::filesystem::temp_directory_path() / "mosaic-dependency").string();
    }
    config.mainStoryboardName = application.mainStoryboardName;
    config.aotArtifactPath = resolvedAotImagePath;
    for (const std::string& spec : preloadGuestImages) {
        const size_t separator = spec.find('=');
        if (separator == std::string::npos || separator == 0U || separator + 1U >= spec.size()) {
            std::cerr << "mosaic-run: --preload-guest-image expects SOURCE=GUEST\n";
            return 64;
        }
        config.preloadedGuestImages.push_back(
            {spec.substr(0U, separator), spec.substr(separator + 1U)});
    }
    for (int index = bundleIndex + 1; index < argc; ++index) {
        config.arguments.emplace_back(argv[index]);
    }
    config.environment = {
        "HOME=/var/mobile",
        "TMPDIR=/tmp",
        "PATH=/usr/bin:/bin",
    };

    mosaic::legacy32::Legacy32ApplicationRunResult result;
    status = mosaic::legacy32::Legacy32ApplicationRunner::run(config, result);
    if (!status) {
        std::cerr << "mosaic-run: Legacy32: " << status.message;
        if (!result.diagnostic.empty()) std::cerr << " (" << result.diagnostic << ")";
        std::cerr << '\n';
        return 1;
    }

    std::cout << "Application: " << application.displayName << '\n'
              << "Bundle ID:   " << application.bundleIdentifier << '\n'
              << "Executable:  " << application.executablePath << '\n'
              << "Architecture:" << ' ' << architectureName(image.architecture) << '\n'
              << "Legacy32 images:" << ' ' << result.loadedImageCount << '\n'
              << "Platform imports:" << ' ' << result.platformImportCount << '\n'
              << "ObjC methods:" << ' ' << result.objectiveCMethodCount << '\n'
              << "C ABI symbols:" << ' ' << result.cAbiSymbolCount << '\n'
              << "Dependency images:" << ' ' << result.dependencyImageCount << '\n'
              << "Dependency blockers:" << ' ' << result.dependencyBlockerCount << '\n'
              << "Dependency state:" << ' '
              << (result.dependencyStateCacheHit ? "cache-hit" : "rebuilt") << '\n';
    if (aotAuto) {
        std::cout << "AOT32 cache: " << (automaticAotCacheHit ? "hit" : "rebuilt") << '\n';
    }
    std::cout << "Backend:    " << (result.usedAOT ? "AOT32" : "Dynarmic") << '\n';
    if (result.usedAOT) {
        std::cout << "AOT32 boundaries:" << ' ' << result.aotRuntimeBoundaries << '\n';
    } else {
        std::cout << "Dynarmic ticks:" << ' ' << result.ticksExecuted << '\n';
    }
    std::cout << "Execution:  " << (result.exited ? "EXITED" : "STOPPED") << " (" << result.exitCode
              << ")\n";
    if (MosaicUIKitPresenterPresentedWindowCount() != 0 &&
        std::getenv("MOSAIC_LEGACY32_NO_UI_LOOP") == nullptr) {
        MosaicUIKitPresenterRunEventLoop();
    }
    return result.exited ? result.exitCode : 1;
}
#endif

void printImportAuditProviderSummary(const std::string& path) {
    std::ifstream file(path);
    if (!file) return;
    size_t rows = 0;
    std::set<std::string> images;
    std::map<std::string, size_t> providers;
    std::string line;
    while (std::getline(file, line)) {
        std::vector<std::string_view> fields;
        std::string_view remaining(line);
        for (;;) {
            const auto tab = remaining.find('\t');
            if (tab == std::string_view::npos) {
                fields.push_back(remaining);
                break;
            }
            fields.push_back(remaining.substr(0, tab));
            remaining.remove_prefix(tab + 1);
        }
        if (fields.size() < 4) continue;
        ++rows;
        images.emplace(fields[0]);
        const auto provider = fields.size() >= 5 ? fields[4] : fields[1];
        ++providers[std::string(provider)];
    }
    std::vector<std::pair<size_t, std::string>> ranked;
    ranked.reserve(providers.size());
    for (const auto& [provider, count] : providers) {
        ranked.emplace_back(count, provider);
    }
    std::sort(ranked.begin(), ranked.end(),
              [](const auto& left, const auto& right) {
                  return left.first != right.first
                      ? left.first > right.first
                      : left.second < right.second;
              });
    std::cout << "Import audit: " << rows << " unresolved imports across "
              << images.size() << " images\n";
    constexpr size_t kMaximumProviders = 12;
    for (size_t index = 0; index < ranked.size() && index < kMaximumProviders;
         ++index) {
        std::cout << "  " << ranked[index].first << '\t'
                  << ranked[index].second << '\n';
    }
}

void printUsage(std::ostream& stream) {
    stream << "Usage: mosaic-run [--host-appkit] [--imported-guest] [--initialization-trace] "
              "[--darwin-runtime-root DIR] [--prepare|--execute|--initialization-probe] "
              "[--aot FILE|--aot-auto] [--objc-abi-catalog FILE] [--c-abi-catalog FILE] "
              "[--guest-system-root DIR] [--preload-guest-image SOURCE=GUEST] "
              "[--import-audit FILE] [--import-audit-all] <application.app> "
              "[arguments...]\n"
              "\n"
              "Validate a macOS application bundle and print Mosaic's launch preflight.\n"
              "With --prepare, resolve native symbols and apply Mach-O fixups.\n"
              "With --execute, invoke LC_MAIN from a protected guest mapping.\n"
              "With --initialization-probe, execute initializers and stop before LC_MAIN.\n"
              "With --aot FILE, execute a matching file-backed AOT image (including ARM32 .mo32 artifacts).\n"
              "With --aot-auto, content-address and reuse or compile an ARM32 .mo32 artifact automatically.\n"
              "With --objc-abi-catalog FILE, merge exact ARM32 Objective-C ABI metadata.\n"
              "With --c-abi-catalog FILE, apply exact ARM32 C/data import contracts.\n"
              "With --guest-system-root DIR, mount DIR as the isolated ARM32 guest root for "
              "/System, /usr and /Library dependencies.\n"
              "With --preload-guest-image SOURCE=GUEST, add an ARM32 bundle/framework root to the "
              "prepared guest image set. The option may be repeated.\n"
              "With --host-appkit, forward AppKit to macOS instead of the headless shim.\n"
              "With --prepare --import-audit FILE, record every unresolved strong import of the "
              "prepared closure in FILE (TSV: image, library, ordinal, symbol, provider) instead of "
              "stopping at the first one.\n"
              "With --import-audit-all, additionally plan every Mach-O below Contents/Frameworks, "
              "Contents/SharedFrameworks and Contents/PlugIns as a closure root before auditing.\n"
              "With --initialization-trace, emit compatibility-centric first-use events for model "
              "learning.\n"
              "With --darwin-runtime-root DIR, resolve Darwin system guest dylibs from DIR before "
              "host providers.\n";
}

}  // namespace

int main(int argc, char** argv) {
#if defined(_WIN32)
    if (std::getenv("MOSAIC_CRASH_TRACE") != nullptr) {
        AddVectoredExceptionHandler(1, &traceVectoredException);
    }
#endif
    bool prepare = false;
    bool execute = false;
    bool initializationProbe = false;
    bool hostAppKit = false;
    bool initializationTrace = false;
    bool importedGuest = false;
    bool aotAuto = false;
    std::string aotImagePath;
    std::string darwinRuntimeRoot;
    std::string objectiveCAbiCatalogPath;
    std::string cAbiCatalogPath;
    std::string guestSystemRoot;
    std::vector<std::string> preloadGuestImages;
    std::string importAuditPath;
    bool importAuditAll = false;
    int bundleIndex = 1;
    for (; bundleIndex < argc; ++bundleIndex) {
        const std::string_view option(argv[bundleIndex]);
        if (option == "--help") {
            printUsage(std::cout);
            return 0;
        }
        if (option == "--prepare" && !prepare && !execute && !initializationProbe) {
            prepare = true;
            continue;
        }
        if (option == "--execute" && !prepare && !execute && !initializationProbe) {
            execute = true;
            continue;
        }
        if (option == "--initialization-probe" && !prepare && !execute && !initializationProbe) {
            initializationProbe = true;
            initializationTrace = true;
            continue;
        }
        if (option == "--host-appkit" && !hostAppKit) {
            hostAppKit = true;
            continue;
        }
        if (option == "--imported-guest" && !importedGuest) {
            importedGuest = true;
            continue;
        }
        if (option == "--initialization-trace" && !initializationTrace) {
            initializationTrace = true;
            continue;
        }
        if (option == "--aot" && aotImagePath.empty() && bundleIndex + 1 < argc) {
            aotImagePath = argv[++bundleIndex];
            continue;
        }
        if (option == "--aot-auto" && !aotAuto) {
            aotAuto = true;
            continue;
        }
        if (option == "--darwin-runtime-root" && darwinRuntimeRoot.empty() &&
            bundleIndex + 1 < argc) {
            darwinRuntimeRoot = argv[++bundleIndex];
            continue;
        }
        if (option == "--objc-abi-catalog" && objectiveCAbiCatalogPath.empty() &&
            bundleIndex + 1 < argc) {
            objectiveCAbiCatalogPath = argv[++bundleIndex];
            continue;
        }
        if (option == "--c-abi-catalog" && cAbiCatalogPath.empty() && bundleIndex + 1 < argc) {
            cAbiCatalogPath = argv[++bundleIndex];
            continue;
        }
        if (option == "--guest-system-root" && guestSystemRoot.empty() && bundleIndex + 1 < argc) {
            guestSystemRoot = argv[++bundleIndex];
            continue;
        }
        if (option == "--import-audit" && importAuditPath.empty() && bundleIndex + 1 < argc) {
            importAuditPath = argv[++bundleIndex];
            continue;
        }
        if (option == "--import-audit-all" && !importAuditAll) {
            importAuditAll = true;
            continue;
        }
        if (option == "--preload-guest-image" && bundleIndex + 1 < argc) {
            preloadGuestImages.emplace_back(argv[++bundleIndex]);
            continue;
        }
        break;
    }
    if (bundleIndex >= argc || ((!execute && !initializationProbe) && bundleIndex + 1 != argc) ||
        (initializationProbe && bundleIndex + 1 != argc)) {
        printUsage(std::cerr);
        return 64;
    }

    if (initializationTrace) {
#ifdef _WIN32
        _putenv_s("MOSAIC_INITIALIZATION_TRACE", "1");
#else
        setenv("MOSAIC_INITIALIZATION_TRACE", "1", 1);
#endif
    }

    if (!importAuditPath.empty()) {
        // Unresolved imports are bound to 0 while auditing, so guest code
        // must never run in this mode.
        if (!prepare) {
            std::cerr << "mosaic-run: --import-audit requires --prepare\n";
            return 64;
        }
        if (importAuditAll) {
#ifdef _WIN32
            _putenv_s("MOSAIC_IMPORT_AUDIT_ALL", "1");
#else
            setenv("MOSAIC_IMPORT_AUDIT_ALL", "1", 1);
#endif
        }
        std::remove(importAuditPath.c_str());
#ifdef _WIN32
        _putenv_s("MOSAIC_IMPORT_AUDIT", importAuditPath.c_str());
#else
        setenv("MOSAIC_IMPORT_AUDIT", importAuditPath.c_str(), 1);
#endif
    } else if (importAuditAll) {
        std::cerr << "mosaic-run: --import-audit-all requires --import-audit FILE\n";
        return 64;
    }

    if (!darwinRuntimeRoot.empty()) {
#ifdef _WIN32
        _putenv_s("MOSAIC_DARWIN_RUNTIME_ROOT", darwinRuntimeRoot.c_str());
#else
        setenv("MOSAIC_DARWIN_RUNTIME_ROOT", darwinRuntimeRoot.c_str(), 1);
#endif
    }

    if (aotAuto && !aotImagePath.empty()) {
        std::cerr << "mosaic-run: --aot and --aot-auto are mutually exclusive\n";
        return 64;
    }
    if (aotAuto && (!execute || initializationProbe)) {
        std::cerr << "mosaic-run: --aot-auto requires --execute\n";
        return 64;
    }
    if (!guestSystemRoot.empty()) {
        std::error_code error;
        if (!std::filesystem::is_directory(guestSystemRoot, error) || error) {
            std::cerr << "mosaic-run: --guest-system-root must name an existing directory\n";
            return 64;
        }
    }

    const std::string_view bundlePath = argv[bundleIndex];
#if defined(MOSAIC_RUN_LEGACY32)
    if (auto legacyResult =
            runLegacy32IfNeeded(bundlePath, argc, argv, bundleIndex, execute, initializationProbe,
                                aotImagePath, aotAuto, objectiveCAbiCatalogPath, cAbiCatalogPath,
                                guestSystemRoot, preloadGuestImages);
        legacyResult.has_value()) {
        return *legacyResult;
    }
    if (!objectiveCAbiCatalogPath.empty() || !cAbiCatalogPath.empty()) {
        std::cerr << "mosaic-run: ABI catalogs require an ARM32 application\n";
        return 64;
    }
    if (aotAuto) {
        std::cerr << "mosaic-run: --aot-auto currently requires an ARM32 application\n";
        return 64;
    }
#endif

    std::shared_ptr<mosaic::aot::AOTExecutionProvider> aotProvider;
    if (!aotImagePath.empty()) {
        if (!execute || initializationProbe) {
            std::cerr << "mosaic-run: --aot requires --execute\n";
            return 64;
        }
        aotProvider = std::make_shared<mosaic::aot::AOTExecutionProvider>();
        const auto aotStatus = aotProvider->loadImage(aotImagePath);
        if (!aotStatus) {
            std::cerr << "mosaic-run: " << aotStatus.message << '\n';
            return 1;
        }
    }
    std::unique_ptr<mosaic::runtime::ApplicationRuntime> runtime;
    if (aotProvider) {
        runtime = std::make_unique<mosaic::runtime::ApplicationRuntime>(
            std::static_pointer_cast<mosaic::exec::ExecutionProvider>(aotProvider));
    } else {
        runtime = std::make_unique<mosaic::runtime::ApplicationRuntime>();
    }
    if (hostAppKit) {
        constexpr auto kAppKit = "/System/Library/Frameworks/AppKit.framework/AppKit";
        runtime->addRoute(kAppKit, {kAppKit, true});
    }
    mosaic::runtime::PreparedApplication prepared;
    mosaic::runtime::ExecutionResult execution;
    mosaic::runtime::LaunchPlan preflightPlan;
    mosaic::core::Status status;
    if (initializationProbe) {
        status = runtime->probeInitialization(std::string(bundlePath), execution);
    } else if (execute) {
        std::vector<std::string> arguments;
        for (int index = bundleIndex + 1; index < argc; ++index) {
            arguments.emplace_back(argv[index]);
        }
        status = aotImagePath.empty()
            ? (importedGuest
                ? runtime->executeImportedGuest(std::string(bundlePath), arguments, execution)
                : runtime->executeMain(std::string(bundlePath), arguments, execution))
            : runtime->executeAOTImage(std::string(bundlePath), aotImagePath,
                                      arguments, execution);
    } else if (prepare && !importAuditPath.empty()) {
        // The audit links through the execution-path resolver so translated
        // host providers count as resolved; the runtime stops before guest
        // memory is installed or any guest code runs.
        status = runtime->executeMain(std::string(bundlePath), {}, execution);
        if (status) {
            std::cout << "Import audit: " << execution.guestImageCount << " guest images, "
                      << execution.fixupCount << " fixups linked; unresolved imports in "
                      << importAuditPath << '\n';
            if (importAuditAll) {
                printImportAuditProviderSummary(importAuditPath);
            }
            return 0;
        }
    } else if (prepare) {
        status = runtime->prepare(std::string(bundlePath), 0, prepared);
    } else {
        status = runtime->preflight(std::string(bundlePath), preflightPlan);
    }
    if (!status) {
        std::cerr << "mosaic-run: " << status.message << '\n';
        return 1;
    }
    const auto& plan = (execute || initializationProbe)
        ? execution.plan : (prepare ? prepared.plan : preflightPlan);

    std::cout << "Application: " << plan.application.displayName << '\n'
              << "Bundle ID:   " << plan.application.bundleIdentifier << '\n'
              << "Executable:  " << plan.application.executablePath << '\n'
              << "Architecture:" << ' ' << architectureName(plan.mainImage.architecture) << '\n'
              << "Segments:    " << plan.mainImage.segments.size() << '\n'
              << "Guest images:" << ' ' << plan.guestImages.size() << '\n'
              << "Mapped size: " << plan.mappedImageSize << " bytes\n"
              << "Signature:   " << (plan.codeSignatureValid ? "valid"
                    : (plan.codeSignatureAccepted ? "unverified (accepted imported guest)" : "invalid"))
              << (plan.adHocSignature ? " (ad-hoc)" : "") << '\n'
              << "CDHash:      " << plan.cdHash << '\n'
              << "Dependencies:\n";
    if (plan.dependencies.empty()) {
        std::cout << "  (none)\n";
    }
    for (const auto& dependency : plan.dependencies) {
        std::cout << "  [" << dispositionName(dependency.disposition) << "] "
                  << dependency.installName;
        if (!dependency.targetInstallName.empty() &&
            dependency.targetInstallName != dependency.installName) {
            std::cout << " -> " << dependency.targetInstallName;
        }
        std::cout << '\n';
    }
    std::cout << "Preflight:   " << (plan.isReady() ? "READY" : "BLOCKED") << '\n';
    if (prepare) {
        std::cout << "Fixup format:" << ' '
                  << fixupEncodingName(prepared.fixups.encoding) << '\n'
                  << "Fixups:     " << prepared.fixups.fixups.size() << " ("
                  << prepared.fixups.rebaseCount() << " rebases, "
                  << prepared.fixups.bindCount() << " binds)\n"
                  << "Preparation:" << ' '
                  << (prepared.isReadyForExecution() ? "READY" : "BLOCKED") << '\n';
    }
    if (execute || initializationProbe) {
        std::cout << "Fixups:     " << execution.fixupCount << '\n'
                  << "Guest images:" << ' ' << execution.guestImageCount << '\n'
                  << "Initializers:" << ' ' << execution.initializerCount << '\n'
                  << "Terminators: " << ' ' << execution.terminatorCount << '\n'
                  << "TLV images:  " << ' ' << execution.threadLocalImageCount << '\n'
                  << "Unwind images:" << ' ' << execution.unwindImageCount << '\n'
                  << "Selectors:   " << execution.selectorCount << '\n'
                  << "ObjC classes:" << ' ' << execution.objectiveCClassCount << '\n'
                  << "ObjC categories:" << ' ' << execution.objectiveCCategoryCount << '\n'
                  << "ObjC protocols:" << ' ' << execution.objectiveCProtocolCount << " ("
                  << execution.objectiveCProtocolMethodCount << " methods)\n"
                  << "ObjC methods:" << ' ' << execution.objectiveCMethodCount << '\n'
                  << "ObjC ivars:  " << execution.objectiveCIvarCount << '\n'
                  << "ObjC +load:  " << execution.objectiveCLoadMethodCount << '\n'
                  << "Image life:  "
                  << (execution.imageRetainedForProcessLifetime ? "process" : "temporary")
                  << '\n'
                  << (initializationProbe ? "Initialization probe: READY\n"
                                          : "Execution:  EXITED (" +
                                                std::to_string(execution.exitCode) + ")\n");
    }
    if (!plan.isReady() || (prepare && !prepared.isReadyForExecution())) {
        return 2;
    }
    return execute ? execution.exitCode : 0;
}
