#include <mosaic/runtime/ApplicationRuntime.h>

#include <dlfcn.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <set>
#include <unordered_map>
#include <vector>

#include <mosaic/exec/NativeJITProvider.h>
#include <mosaic/exec/ScriptedRegions.h>
#include <mosaic/aot/AOTImage.h>
#include <mosaic/foundation/FoundationOverlay.h>
#include <mosaic/runtime/ServiceContractBridge.h>
#include <mosaic/xpc/GuestIPC.h>

#include "ThreadLocalVariables.h"

extern "C" char** environ;

namespace mosaic::runtime {

namespace {

constexpr std::array<std::string_view, 9> kForwardedFrameworks{
    "Foundation", "CoreFoundation", "CoreGraphics", "QuartzCore", "Metal",
    "Security",   "Network",        "CFNetwork",     "AVFoundation",
};
constexpr std::array<std::string_view, 4> kCompatibilityFrameworks{
    "Cocoa", "IOKit", "OpenGL", "CoreServices",
};
constexpr uint32_t kSectionTypeMask = 0xff;
constexpr uint32_t kModuleInitializerPointers = 0x9;
constexpr uint32_t kModuleTerminatorPointers = 0xa;
constexpr uint32_t kInitializerOffsets = 0x16;

struct GuestProgramVariables {
    const void* machHeader = nullptr;
    int* argumentCount = nullptr;
    const char*** argumentValues = nullptr;
    const char*** environment = nullptr;
    const char** programName = nullptr;
};

struct GuestInitializerContext {
    int argumentCount = 0;
    const char* const* argumentValues = nullptr;
    const char* const* environment = nullptr;
    const char* const* apple = nullptr;
    const GuestProgramVariables* variables = nullptr;
};

[[noreturn]] void legacyDyldStubBinderSentinel() {
    std::abort();
}

bool initializationTraceEnabled() {
    const char* value = std::getenv("MOSAIC_INITIALIZATION_TRACE");
    return value != nullptr && value[0] != '\0' && std::strcmp(value, "0") != 0 &&
           std::strcmp(value, "false") != 0 && std::strcmp(value, "off") != 0;
}

std::string initializationTraceToken(std::string_view value) {
    std::string result(value);
    for (char& c : result) {
        const unsigned char byte = static_cast<unsigned char>(c);
        if (byte <= 0x20 || byte == 0x7f) c = '_';
    }
    return result;
}

void emitInitializationTrace(std::string_view event,
                             std::string_view path = {},
                             std::string_view provider = {},
                             std::string_view symbol = {},
                             std::optional<size_t> count = std::nullopt,
                             std::string_view bundle = {},
                             std::string_view version = {}) {
    if (!initializationTraceEnabled()) return;
    const std::string safeEvent = initializationTraceToken(event);
    const std::string safePath = initializationTraceToken(path);
    const std::string safeProvider = initializationTraceToken(provider);
    const std::string safeSymbol = initializationTraceToken(symbol);
    const std::string safeBundle = initializationTraceToken(bundle);
    const std::string safeVersion = initializationTraceToken(version);
    std::fprintf(stderr, "[MosaicInit] event=%s", safeEvent.c_str());
    if (!safePath.empty()) std::fprintf(stderr, " path=%s", safePath.c_str());
    if (!safeProvider.empty()) std::fprintf(stderr, " provider=%s", safeProvider.c_str());
    if (!safeSymbol.empty()) std::fprintf(stderr, " symbol=%s", safeSymbol.c_str());
    if (count.has_value()) std::fprintf(stderr, " count=%zu", *count);
    if (!safeBundle.empty()) std::fprintf(stderr, " bundle=%s", safeBundle.c_str());
    if (!safeVersion.empty()) std::fprintf(stderr, " version=%s", safeVersion.c_str());
    std::fputc('\n', stderr);
    std::fflush(stderr);
}

struct RetainedExecution {
    std::vector<std::shared_ptr<exec::ExecutableMemory>> memories;
    std::vector<std::shared_ptr<void>> runtimeObjects;
};

struct DynamicUnwindSections {
    uintptr_t dsoBase = 0;
    uintptr_t dwarfSection = 0;
    size_t dwarfSectionLength = 0;
    uintptr_t compactUnwindSection = 0;
    size_t compactUnwindSectionLength = 0;
};

struct GuestUnwindRecord {
    uint64_t imageStart = 0;
    uint64_t imageEnd = 0;
    DynamicUnwindSections sections;
};

std::mutex& guestUnwindMutex() {
    static auto* mutex = new std::mutex;
    return *mutex;
}

std::vector<GuestUnwindRecord>& guestUnwindRecords() {
    static auto* records = new std::vector<GuestUnwindRecord>;
    return *records;
}

extern "C" int findGuestUnwindSections(uintptr_t address,
                                        DynamicUnwindSections* sections) {
    if (sections == nullptr) {
        return 0;
    }
    std::lock_guard lock(guestUnwindMutex());
    for (const auto& record : guestUnwindRecords()) {
        if (address >= record.imageStart && address < record.imageEnd) {
            *sections = record.sections;
            return 1;
        }
    }
    return 0;
}

core::Status registerGuestUnwindInfo(const loader::MappedImage& image,
                                     bool& registered) {
    registered = false;
    GuestUnwindRecord record;
    record.imageStart = image.loadAddress();
    if (image.bytes().size() > std::numeric_limits<uint64_t>::max() - record.imageStart) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "guest unwind image range overflows");
    }
    record.imageEnd = record.imageStart + image.bytes().size();
    record.sections.dsoBase = record.imageStart;
    for (const auto& segment : image.info().segments) {
        for (const auto& section : segment.sections) {
            if (section.name != "__eh_frame" && section.name != "__unwind_info") {
                continue;
            }
            const auto address = image.runtimeAddressForVMAddress(section.virtualAddress);
            if (!address.has_value()) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "guest unwind section is outside mapped memory");
            }
            if (section.name == "__eh_frame") {
                record.sections.dwarfSection = *address;
                record.sections.dwarfSectionLength = static_cast<size_t>(section.size);
            } else {
                record.sections.compactUnwindSection = *address;
                record.sections.compactUnwindSectionLength =
                    static_cast<size_t>(section.size);
            }
        }
    }
    if (record.sections.dwarfSectionLength == 0 &&
        record.sections.compactUnwindSectionLength == 0) {
        return core::Status::ok();
    }

    using Finder = int (*)(uintptr_t, DynamicUnwindSections*);
    using AddFinder = int (*)(Finder);
    static std::once_flag finderOnce;
    static int finderResult = std::numeric_limits<int>::min();
    std::call_once(finderOnce, [] {
        auto* symbol = dlsym(RTLD_DEFAULT, "__unw_add_find_dynamic_unwind_sections");
        if (symbol == nullptr) {
            return;
        }
        const auto addFinder = reinterpret_cast<AddFinder>(symbol);
        finderResult = addFinder(&findGuestUnwindSections);
    });
    if (finderResult == 0) {
        std::lock_guard lock(guestUnwindMutex());
        guestUnwindRecords().push_back(record);
        registered = true;
        return core::Status::ok();
    }

    if (record.sections.dwarfSectionLength != 0) {
        using AddEHFrameSection = void (*)(uintptr_t);
        auto* symbol = dlsym(RTLD_DEFAULT, "__unw_add_dynamic_eh_frame_section");
        if (symbol != nullptr) {
            const auto addEHFrameSection = reinterpret_cast<AddEHFrameSection>(symbol);
            addEHFrameSection(record.sections.dwarfSection);
            registered = true;
            return core::Status::ok();
        }
    }
    return core::Status::error(
        core::StatusCode::Unsupported,
        "host libunwind cannot register the guest image's unwind metadata");
}

void retainExecution(std::vector<std::shared_ptr<exec::ExecutableMemory>> memories,
                     std::vector<std::shared_ptr<void>> runtimeObjects) {
    static auto* mutex = new std::mutex;
    static auto* executions = new std::vector<RetainedExecution>;
    std::lock_guard lock(*mutex);
    executions->push_back({std::move(memories), std::move(runtimeObjects)});
}

bool pathIsWithin(const std::filesystem::path& parent,
                  const std::filesystem::path& child) {
    const auto [parentEnd, childEnd] =
        std::mismatch(parent.begin(), parent.end(), child.begin(), child.end());
    (void)childEnd;
    return parentEnd == parent.end();
}

struct RunPathImage {
    std::string path;
    std::vector<std::string> runPaths;
};

using RunPathStack = std::vector<RunPathImage>;

std::optional<std::string> resolveGuestDependencyPath(
    const process::ApplicationInfo& application, const std::string& requesterPath,
    const RunPathStack& runPathStack, std::string_view installName) {
    const std::filesystem::path bundle(application.bundlePath);
    std::vector<std::filesystem::path> candidates;
    constexpr std::string_view kRPath = "@rpath/";
    constexpr std::string_view kLoaderPath = "@loader_path/";
    constexpr std::string_view kExecutablePath = "@executable_path/";
    if (installName.starts_with(kRPath)) {
        const std::filesystem::path suffix(installName.substr(kRPath.size()));
        for (const auto& runPathImage : runPathStack) {
            for (const auto& runPath : runPathImage.runPaths) {
                if (runPath.starts_with(kLoaderPath)) {
                    candidates.push_back(
                        std::filesystem::path(runPathImage.path).parent_path() /
                        runPath.substr(kLoaderPath.size()) / suffix);
                } else if (runPath.starts_with(kExecutablePath)) {
                    candidates.push_back(
                        std::filesystem::path(application.executablePath).parent_path() /
                        runPath.substr(kExecutablePath.size()) / suffix);
                } else if (std::filesystem::path(runPath).is_absolute()) {
                    candidates.push_back(std::filesystem::path(runPath) / suffix);
                }
            }
        }
        candidates.push_back(bundle / "Contents" / "Frameworks" / suffix);
        candidates.push_back(bundle / "Frameworks" / suffix);
    } else if (installName.starts_with(kLoaderPath)) {
        candidates.push_back(std::filesystem::path(requesterPath).parent_path() /
                             installName.substr(kLoaderPath.size()));
    } else if (installName.starts_with(kExecutablePath)) {
        candidates.push_back(std::filesystem::path(application.executablePath).parent_path() /
                             installName.substr(kExecutablePath.size()));
    } else if (std::filesystem::path(installName).is_absolute()) {
        candidates.emplace_back(installName);
    } else {
        return std::nullopt;
    }

    std::error_code error;
    const auto canonicalBundle = std::filesystem::weakly_canonical(bundle, error);
    if (error) {
        return std::nullopt;
    }
    for (const auto& candidate : candidates) {
        if (!std::filesystem::is_regular_file(candidate, error) || error) {
            error.clear();
            continue;
        }
        const auto canonical = std::filesystem::weakly_canonical(candidate, error);
        if (!error && pathIsWithin(canonicalBundle, canonical)) {
            return canonical.string();
        }
        error.clear();
    }
    return std::nullopt;
}

std::string frameworkInstallName(std::string_view framework) {
    return "/System/Library/Frameworks/" + std::string(framework) + ".framework/" +
           std::string(framework);
}

core::Status runInitializers(const loader::MappedImage& image,
                             std::string_view imageIdentity,
                             const GuestInitializerContext& context,
                             size_t& initializerCount) {
    initializerCount = 0;
    bool traceEntered = false;
    for (const auto& segment : image.info().segments) {
        for (const auto& section : segment.sections) {
            const uint32_t sectionType = section.flags & kSectionTypeMask;
            if (sectionType != kModuleInitializerPointers &&
                sectionType != kInitializerOffsets) {
                continue;
            }
            const uint64_t entrySize =
                sectionType == kModuleInitializerPointers ? sizeof(uint64_t) : sizeof(uint32_t);
            if (section.size % entrySize != 0) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "initializer section has a partial entry");
            }
            const auto runtimeAddress =
                image.runtimeAddressForVMAddress(section.virtualAddress);
            if (!runtimeAddress.has_value()) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "initializer section is outside guest memory");
            }
            const auto* entries = reinterpret_cast<const uint8_t*>(*runtimeAddress);
            for (uint64_t index = 0; index < section.size / entrySize; ++index) {
                uint64_t initializerAddress = 0;
                if (sectionType == kModuleInitializerPointers) {
                    std::memcpy(&initializerAddress, entries + index * entrySize,
                                sizeof(initializerAddress));
                } else {
                    uint32_t initializerOffset = 0;
                    std::memcpy(&initializerOffset, entries + index * entrySize,
                                sizeof(initializerOffset));
                    if (initializerOffset >
                        std::numeric_limits<uint64_t>::max() - image.loadAddress()) {
                        return core::Status::error(core::StatusCode::InvalidFormat,
                                                   "initializer offset overflows");
                    }
                    initializerAddress = image.loadAddress() + initializerOffset;
                }
                if (initializerAddress == 0) {
                    continue;
                }
                if (!traceEntered) {
                    emitInitializationTrace("initializer-enter", imageIdentity);
                    traceEntered = true;
                }
                using InitializerFunction = void (*)(
                    int, const char* const*, const char* const*,
                    const char* const*, const GuestProgramVariables*);
                reinterpret_cast<InitializerFunction>(initializerAddress)(
                    context.argumentCount, context.argumentValues,
                    context.environment, context.apple, context.variables);
                ++initializerCount;
            }
        }
    }
    if (traceEntered) {
        emitInitializationTrace("initializer-complete", imageIdentity, {}, {}, initializerCount);
    }
    return core::Status::ok();
}

core::Status registerTerminators(const loader::MappedImage& image,
                                 size_t& terminatorCount) {
    terminatorCount = 0;
    for (const auto& segment : image.info().segments) {
        for (const auto& section : segment.sections) {
            if ((section.flags & kSectionTypeMask) != kModuleTerminatorPointers) {
                continue;
            }
            if (image.info().architecture == loader::Architecture::Arm64e) {
                continue;
            }
            if (section.size % sizeof(uint64_t) != 0) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "terminator section has a partial entry");
            }
            const auto runtimeAddress =
                image.runtimeAddressForVMAddress(section.virtualAddress);
            if (!runtimeAddress.has_value()) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "terminator section is outside guest memory");
            }
            const auto* entries = reinterpret_cast<const uint8_t*>(*runtimeAddress);
            for (uint64_t index = 0; index < section.size / sizeof(uint64_t); ++index) {
                uint64_t terminatorAddress = 0;
                std::memcpy(&terminatorAddress, entries + index * sizeof(uint64_t),
                            sizeof(terminatorAddress));
                const auto executableSegment =
                    std::find_if(image.info().segments.begin(), image.info().segments.end(),
                                 [&image, terminatorAddress](const auto& candidate) {
                                     const auto start = image.runtimeAddressForVMAddress(
                                         candidate.virtualAddress);
                                     return start.has_value() &&
                                            (candidate.initialProtection & 0x4) != 0 &&
                                            terminatorAddress >= *start &&
                                            terminatorAddress - *start < candidate.virtualSize;
                                 });
                if (terminatorAddress == 0 ||
                    executableSegment == image.info().segments.end()) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "terminator does not point to guest code");
                }
                using Terminator = void (*)(void*);
                using CxaAtExit = int (*)(Terminator, void*, void*);
                static const auto cxaAtExit = reinterpret_cast<CxaAtExit>(
                    dlsym(RTLD_DEFAULT, "__cxa_atexit"));
                if (cxaAtExit == nullptr ||
                    cxaAtExit(reinterpret_cast<Terminator>(terminatorAddress), nullptr,
                              reinterpret_cast<void*>(image.loadAddress())) != 0) {
                    return core::Status::error(
                        core::StatusCode::InternalError,
                        "could not register a guest Mach-O terminator");
                }
                ++terminatorCount;
            }
        }
    }
    return core::Status::ok();
}

}  // namespace

bool LaunchPlan::isReady() const {
    const auto hasUnresolved = [](const auto& dependency) {
        return dependency.disposition == DependencyDisposition::Unresolved;
    };
    return mainImage.type == loader::ImageType::Executable &&
           mainImage.entryPointOffset.has_value() && codeSignatureValid &&
           mappedImageSize != 0 && entryPointAddress.has_value() &&
           std::none_of(dependencies.begin(), dependencies.end(), hasUnresolved) &&
           std::all_of(guestImages.begin(), guestImages.end(), [&](const auto& guest) {
               return guest.image.type == loader::ImageType::DynamicLibrary &&
                      guest.codeSignatureValid && guest.mappedImageSize != 0 &&
                      std::none_of(guest.dependencies.begin(), guest.dependencies.end(),
                                   hasUnresolved);
           });
}

bool PreparedApplication::isReadyForExecution() const {
    return plan.isReady() && fixups.present && fixups.applied &&
           std::all_of(guestImages.begin(), guestImages.end(), [](const auto& guest) {
               return guest.fixups.present && guest.fixups.applied;
           });
}

ApplicationRuntime::ApplicationRuntime()
    : ApplicationRuntime(std::make_shared<exec::NativeJITProvider>()) {}

ApplicationRuntime::ApplicationRuntime(
    std::shared_ptr<exec::ExecutionProvider> executionProvider)
    : executionProvider_(std::move(executionProvider)) {
    router_.addRoute("/usr/lib/libSystem.B.dylib", {"/usr/lib/libSystem.B.dylib", true});
    router_.addRoute("/usr/lib/libc++.1.dylib", {"/usr/lib/libc++.1.dylib", true});
    router_.addRoute("/usr/lib/libobjc.A.dylib", {"/usr/lib/libobjc.A.dylib", true});
    router_.addRoute("/System/Library/Frameworks/AppKit.framework/AppKit",
                     {"@mosaic/AppKit", false});
    for (const auto framework : kCompatibilityFrameworks) {
        router_.addRoute(frameworkInstallName(framework),
                         {"@mosaic/" + std::string(framework), false});
    }
    for (const auto framework : kForwardedFrameworks) {
        const auto installName = frameworkInstallName(framework);
        router_.addRoute(installName, {installName, true});
    }

    const auto bootstrapLookup =
        reinterpret_cast<uint64_t>(&xpc::mosaic_bootstrap_look_up);
    registerCompatibilitySymbol("bootstrap_look_up", bootstrapLookup);
    registerCompatibilitySymbol("_bootstrap_look_up", bootstrapLookup);

    const auto xpcCreate =
        reinterpret_cast<uint64_t>(&xpc::mosaic_xpc_connection_create);
    registerCompatibilitySymbol("xpc_connection_create", xpcCreate);
    registerCompatibilitySymbol("_xpc_connection_create", xpcCreate);

    const auto xpcCreateMachService = reinterpret_cast<uint64_t>(
        &xpc::mosaic_xpc_connection_create_mach_service);
    registerCompatibilitySymbol("xpc_connection_create_mach_service",
                                xpcCreateMachService);
    registerCompatibilitySymbol("_xpc_connection_create_mach_service",
                                xpcCreateMachService);

    if (const char* directory = std::getenv("MOSAIC_SUPPORT_PACK_DIR");
        directory != nullptr && directory[0] != '\0') {
        // Support-pack service contracts are useful for local providers and
        // negative knowledge, but unsigned pack metadata does not authorize
        // host-launchd access. The default bridge therefore keeps host exposure
        // disabled unless a trusted caller explicitly opts in elsewhere.
        (void)loadAndApplyDefaultGuestServiceSupportPacks(directory);
    }
}

core::Status ApplicationRuntime::preflight(const std::string& bundlePath, LaunchPlan& out) const {
    return preflightImpl(bundlePath, out, false);
}

core::Status ApplicationRuntime::preflightImpl(const std::string& bundlePath, LaunchPlan& out,
                                               bool allowUnverifiedSignatures) const {
    LaunchPlan plan;
    auto status = bundleInspector_.inspect(bundlePath, plan.application);
    if (!status) {
        return status;
    }
    status = loader_.inspectImage(plan.application.executablePath, plan.mainImage);
    if (!status) {
        return status;
    }
    if (plan.mainImage.type != loader::ImageType::Executable) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "CFBundleExecutable is not a Mach-O executable");
    }
    if (!plan.mainImage.entryPointOffset.has_value()) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Mach-O executable has no LC_MAIN entry point");
    }

    loader::CodeSignatureInfo signature;
    status = signatureVerifier_.verify(plan.application.executablePath, plan.mainImage, signature);
    if (!status) {
        const bool probeSafeFailure =
            status.code == core::StatusCode::Unsupported ||
            status.code == core::StatusCode::IntegrityFailure;
        if (!allowUnverifiedSignatures || !probeSafeFailure) {
            return status;
        }
        emitInitializationTrace("signature-probe-bypass", plan.application.executablePath);
    } else {
        plan.codeSignatureValid = signature.codeSlotsValid;
        if (!signature.codeDirectories.empty()) {
            const auto& directory = signature.codeDirectories.front();
            plan.cdHash = directory.cdHash;
            plan.adHocSignature = directory.adHoc;
        }
    }

    loader::MappedImage mappedImage;
    status = loader_.materializeImage(plan.application.executablePath, 0, mappedImage);
    if (!status) {
        return status;
    }
    plan.mappedImageSize = mappedImage.bytes().size();
    plan.entryPointAddress = mappedImage.entryPointAddress();

    std::set<std::string> visitingGuestImages;
    std::set<std::string> completedGuestImages;
    std::function<core::Status(const std::string&, const RunPathStack&)>
        inspectGuestImage;
    std::function<core::Status(const std::string&, const loader::ImageInfo&,
                               std::vector<DependencyPlan>&, const RunPathStack&)>
        classifyDependencies;
    classifyDependencies =
        [&](const std::string& requesterPath, const loader::ImageInfo& requester,
            std::vector<DependencyPlan>& dependencies,
            const RunPathStack& inheritedRunPaths) -> core::Status {
        RunPathStack activeRunPaths = inheritedRunPaths;
        activeRunPaths.insert(activeRunPaths.begin(),
                              {requesterPath, requester.runPaths});
        for (size_t dependencyIndex = 0;
             dependencyIndex < requester.dependencies.size(); ++dependencyIndex) {
            const auto& installName = requester.dependencies[dependencyIndex];
            DependencyPlan dependency;
            dependency.installName = installName;
            if (const auto route = router_.resolve(installName)) {
                dependency.targetInstallName = route->targetInstallName;
                dependency.disposition = route->forwardsToHost
                                             ? DependencyDisposition::HostForward
                                             : DependencyDisposition::CompatibilityLayer;
            } else if (const auto guestPath = resolveGuestDependencyPath(
                           plan.application, requesterPath, activeRunPaths,
                           installName)) {
                dependency.targetInstallName = *guestPath;
                dependency.disposition = DependencyDisposition::GuestImage;
                auto dependencyStatus =
                    inspectGuestImage(*guestPath, activeRunPaths);
                if (!dependencyStatus) {
                    return dependencyStatus;
                }
            } else if (std::find(requester.weakDependencyIndexes.begin(),
                                 requester.weakDependencyIndexes.end(),
                                 dependencyIndex) !=
                       requester.weakDependencyIndexes.end()) {
                dependency.disposition = DependencyDisposition::WeakMissing;
            }
            dependencies.push_back(std::move(dependency));
        }
        return core::Status::ok();
    };
    inspectGuestImage = [&](const std::string& path,
                            const RunPathStack& inheritedRunPaths) -> core::Status {
        if (completedGuestImages.contains(path)) {
            return core::Status::ok();
        }
        if (!visitingGuestImages.insert(path).second) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "cyclic guest dylib dependencies are not supported");
        }
        GuestImagePlan guest;
        guest.path = path;
        auto guestStatus = loader_.inspectImage(path, guest.image);
        if (!guestStatus) {
            return guestStatus;
        }
        if (guest.image.type != loader::ImageType::DynamicLibrary) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "private bundle dependency is not a Mach-O dylib");
        }
        loader::CodeSignatureInfo guestSignature;
        guestStatus = signatureVerifier_.verify(path, guest.image, guestSignature);
        if (!guestStatus) {
            const bool probeSafeFailure =
                guestStatus.code == core::StatusCode::Unsupported ||
                guestStatus.code == core::StatusCode::IntegrityFailure;
            if (!allowUnverifiedSignatures || !probeSafeFailure) {
                return guestStatus;
            }
            emitInitializationTrace("signature-probe-bypass", path);
        } else {
            guest.codeSignatureValid = guestSignature.codeSlotsValid;
        }
        loader::MappedImage guestMapping;
        guestStatus = loader_.materializeImage(path, 0, guestMapping);
        if (!guestStatus) {
            return guestStatus;
        }
        guest.mappedImageSize = guestMapping.bytes().size();
        guestStatus = classifyDependencies(path, guest.image, guest.dependencies,
                                           inheritedRunPaths);
        if (!guestStatus) {
            return guestStatus;
        }
        visitingGuestImages.erase(path);
        completedGuestImages.insert(path);
        plan.guestImages.push_back(std::move(guest));
        return core::Status::ok();
    };
    status = classifyDependencies(plan.application.executablePath, plan.mainImage,
                                  plan.dependencies, {});
    if (!status) {
        return status;
    }
    out = std::move(plan);
    return core::Status::ok();
}

core::Status ApplicationRuntime::prepare(const std::string& bundlePath, uint64_t loadAddress,
                                         PreparedApplication& out) const {
    return prepareAtAddresses(bundlePath, loadAddress, {}, out);
}

core::Status ApplicationRuntime::prepareAtAddresses(
    const std::string& bundlePath, uint64_t loadAddress,
    const std::unordered_map<std::string, uint64_t>& guestLoadAddresses,
    PreparedApplication& out, bool allowUnverifiedSignatures) const {
    PreparedApplication prepared;
    auto status = preflightImpl(bundlePath, prepared.plan, allowUnverifiedSignatures);
    if (!status) {
        return status;
    }
    if (!prepared.plan.mainImage.chainedFixups.has_value() &&
        !prepared.plan.mainImage.dyldInfo.has_value()) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Mach-O executable has no supported relocation metadata");
    }
    status = loader_.materializeImage(prepared.plan.application.executablePath, loadAddress,
                                      prepared.image);
    if (!status) {
        return status;
    }
    emitInitializationTrace("image-load", "@main");
    prepared.guestImages.reserve(prepared.plan.guestImages.size());
    for (const auto& guestPlan : prepared.plan.guestImages) {
        if (!guestPlan.image.chainedFixups.has_value() &&
            !guestPlan.image.dyldInfo.has_value()) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "guest dylib has no supported relocation metadata");
        }
        PreparedGuestImage guest;
        guest.plan = guestPlan;
        uint64_t guestLoadAddress = 0;
        if (const auto address = guestLoadAddresses.find(guestPlan.path);
            address != guestLoadAddresses.end()) {
            guestLoadAddress = address->second;
        }
        status = loader_.materializeImage(guestPlan.path, guestLoadAddress, guest.image);
        if (!status) {
            return status;
        }
        emitInitializationTrace("image-load", guestPlan.path);
        prepared.guestImages.push_back(std::move(guest));
    }

    const bool usesAppKitCompatibility =
        std::any_of(prepared.plan.dependencies.begin(), prepared.plan.dependencies.end(),
                    [](const auto& dependency) {
                        return dependency.disposition ==
                                   DependencyDisposition::CompatibilityLayer &&
                               dependency.targetInstallName == "@mosaic/AppKit";
                    }) ||
        std::any_of(prepared.plan.guestImages.begin(), prepared.plan.guestImages.end(),
                    [](const auto& guest) {
                        return std::any_of(
                            guest.dependencies.begin(), guest.dependencies.end(),
                            [](const auto& dependency) {
                                return dependency.disposition ==
                                           DependencyDisposition::CompatibilityLayer &&
                                       dependency.targetInstallName == "@mosaic/AppKit";
                            });
                    });
    if (usesAppKitCompatibility) {
        status = appKit_.initializeRuntime();
        if (!status) {
            return status;
        }
    }

    std::unordered_map<std::string, std::shared_ptr<void>> libraries;
    std::unordered_map<std::string, std::unordered_map<std::string, uint64_t>> guestExports;
    for (const auto& guest : prepared.guestImages) {
        auto& exports = guestExports[guest.plan.path];
        for (const auto& symbol : guest.plan.image.exports) {
            if (symbol.isReexport()) {
                continue;
            }
            const uint64_t address = symbol.isAbsolute()
                                         ? symbol.imageOffset
                                         : guest.image.loadAddress() + symbol.imageOffset;
            if (!symbol.isAbsolute() &&
                !guest.image.offsetForRuntimeAddress(address).has_value()) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "guest dylib export points outside its image");
            }
            exports.emplace(symbol.name, address);
        }
    }
    bool madeReexportProgress = true;
    while (madeReexportProgress) {
        madeReexportProgress = false;
        for (const auto& guest : prepared.guestImages) {
            auto& exports = guestExports.at(guest.plan.path);
            for (const size_t dependencyIndex :
                 guest.plan.image.reexportedDependencyIndexes) {
                if (dependencyIndex >= guest.plan.dependencies.size()) {
                    return core::Status::error(
                        core::StatusCode::InvalidFormat,
                        "guest dylib LC_REEXPORT_DYLIB ordinal is invalid");
                }
                const auto& dependency = guest.plan.dependencies[dependencyIndex];
                if (dependency.disposition != DependencyDisposition::GuestImage) {
                    continue;
                }
                const auto targetImage = guestExports.find(dependency.targetInstallName);
                if (targetImage == guestExports.end()) {
                    continue;
                }
                for (const auto& [name, address] : targetImage->second) {
                    const auto [position, inserted] = exports.emplace(name, address);
                    (void)position;
                    madeReexportProgress = madeReexportProgress || inserted;
                }
            }
            for (const auto& symbol : guest.plan.image.exports) {
                if (!symbol.isReexport() || exports.contains(symbol.name)) {
                    continue;
                }
                if (symbol.reexportOrdinal == 0 ||
                    symbol.reexportOrdinal > guest.plan.dependencies.size()) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "guest dylib re-export ordinal is invalid");
                }
                const auto& dependency =
                    guest.plan.dependencies[static_cast<size_t>(symbol.reexportOrdinal - 1)];
                if (dependency.disposition != DependencyDisposition::GuestImage) {
                    continue;
                }
                const auto targetImage = guestExports.find(dependency.targetInstallName);
                if (targetImage == guestExports.end()) {
                    continue;
                }
                const auto targetSymbol = targetImage->second.find(symbol.importName);
                if (targetSymbol == targetImage->second.end()) {
                    continue;
                }
                exports.emplace(symbol.name, targetSymbol->second);
                madeReexportProgress = true;
            }
        }
    }

    std::set<std::string> tracedProviders;
    const auto resolverFor =
        [this, &libraries, &guestExports, &tracedProviders](
            const std::vector<DependencyPlan>& dependencies) {
        return loader::SymbolResolver(
            [this, &libraries, &guestExports, &tracedProviders,
             &dependencies](const loader::ImportedSymbol& imported)
                -> std::optional<uint64_t> {
                if (imported.name == "dyld_stub_binder" ||
                    imported.name == "_dyld_stub_binder") {
                    return reinterpret_cast<uint64_t>(&legacyDyldStubBinderSentinel);
                }
                if (const auto registered = compatibilitySymbols_.find(imported.name);
                    registered != compatibilitySymbols_.end()) {
                    return registered->second;
                }

                void* handle = RTLD_DEFAULT;
                if (imported.libraryOrdinal > 0) {
                    const auto dependencyIndex =
                        static_cast<size_t>(imported.libraryOrdinal - 1);
                    if (dependencyIndex >= dependencies.size()) {
                        return std::nullopt;
                    }
                    const auto& dependency = dependencies[dependencyIndex];
                    if (initializationTraceEnabled() &&
                        (dependency.disposition == DependencyDisposition::GuestImage ||
                         dependency.disposition == DependencyDisposition::CompatibilityLayer ||
                         dependency.disposition == DependencyDisposition::HostForward)) {
                        const std::string& provider = dependency.targetInstallName.empty()
                            ? dependency.installName : dependency.targetInstallName;
                        if (!provider.empty() && tracedProviders.emplace(provider).second) {
                            emitInitializationTrace(
                                "provider-first-bind", {}, provider, imported.name);
                        }
                    }
                    if (dependency.disposition == DependencyDisposition::GuestImage) {
                        const auto image = guestExports.find(dependency.targetInstallName);
                        if (image == guestExports.end()) {
                            return std::nullopt;
                        }
                        const auto symbol = image->second.find(imported.name);
                        return symbol == image->second.end()
                                   ? std::nullopt
                                   : std::optional<uint64_t>(symbol->second);
                    }
                    if (dependency.disposition ==
                        DependencyDisposition::CompatibilityLayer) {
                        if (dependency.targetInstallName == "@mosaic/AppKit") {
                            if (const auto appKitSymbol = appKit_.symbolAddressFor(imported.name);
                                appKitSymbol.has_value()) {
                                return appKitSymbol;
                            }
                        }

                        std::string_view lookupName = imported.name;
                        if (!lookupName.empty() && lookupName.front() == '_') {
                            lookupName.remove_prefix(1);
                        }
                        const std::string terminatedName(lookupName);
                        if (void* symbol = dlsym(RTLD_DEFAULT, terminatedName.c_str())) {
                            return reinterpret_cast<uint64_t>(symbol);
                        }
                        if (const auto appKitSymbol = appKit_.symbolAddressFor(imported.name);
                            appKitSymbol.has_value()) {
                            return appKitSymbol;
                        }
                        return std::nullopt;
                    }
                    if (dependency.disposition != DependencyDisposition::HostForward) {
                        return std::nullopt;
                    }
                    auto library = libraries.find(dependency.targetInstallName);
                    if (library == libraries.end()) {
                        void* opened = dlopen(dependency.targetInstallName.c_str(),
                                              RTLD_LAZY | RTLD_LOCAL);
                        if (opened == nullptr) {
                            return std::nullopt;
                        }
                        auto retained = std::shared_ptr<void>(opened, [](void* value) {
                            if (value != nullptr) {
                                dlclose(value);
                            }
                        });
                        library = libraries
                                      .emplace(dependency.targetInstallName,
                                               std::move(retained))
                                      .first;
                    }
                    handle = library->second.get();
                } else {
                    for (const auto& [path, exports] : guestExports) {
                        (void)path;
                        if (const auto symbol = exports.find(imported.name);
                            symbol != exports.end()) {
                            return symbol->second;
                        }
                    }
                    if (const auto appKitSymbol = appKit_.symbolAddressFor(imported.name);
                        appKitSymbol.has_value()) {
                        return appKitSymbol;
                    }
                }

                std::string_view lookupName = imported.name;
                if (!lookupName.empty() && lookupName.front() == '_') {
                    lookupName.remove_prefix(1);
                }
                const std::string terminatedName(lookupName);
                if (void* symbol = dlsym(handle, terminatedName.c_str())) {
                    return reinterpret_cast<uint64_t>(symbol);
                }
                return std::nullopt;
            });
    };

    const auto applyFixups =
        [this](const std::string& path, loader::MappedImage& image,
               const loader::SymbolResolver& resolver,
               loader::ChainedFixupsInfo& fixups) -> core::Status {
        const bool chained = image.info().chainedFixups.has_value();
        emitInitializationTrace("fixup-enter", path,
                                chained ? "chained" : "legacy-dyld");
        const auto fixupStatus = chained
            ? chainedFixups_.apply(path, image, resolver, fixups)
            : legacyDyldFixups_.apply(path, image, resolver, fixups);
        if (fixupStatus) {
            emitInitializationTrace("fixup-complete", path,
                                    chained ? "chained" : "legacy-dyld", {},
                                    fixups.fixups.size());
        }
        return fixupStatus;
    };

    for (auto& guest : prepared.guestImages) {
        const auto resolver = resolverFor(guest.plan.dependencies);
        status = applyFixups(guest.plan.path, guest.image, resolver, guest.fixups);
        if (!status) {
            return status;
        }
        bool threadLocalsPrepared = false;
        status = detail::prepareThreadLocalVariables(
            guest.image, prepared.retainedRuntimeObjects, threadLocalsPrepared);
        if (!status) {
            return status;
        }
        prepared.threadLocalImageCount += threadLocalsPrepared ? 1 : 0;
        status = objc::prepareImage(guest.image, guest.objectiveC);
        if (!status) {
            return status;
        }
    }
    const auto mainResolver = resolverFor(prepared.plan.dependencies);
    status = applyFixups(prepared.plan.application.executablePath, prepared.image,
                         mainResolver, prepared.fixups);
    if (!status) {
        return status;
    }
    bool mainThreadLocalsPrepared = false;
    status = detail::prepareThreadLocalVariables(
        prepared.image, prepared.retainedRuntimeObjects, mainThreadLocalsPrepared);
    if (!status) {
        return status;
    }
    prepared.threadLocalImageCount += mainThreadLocalsPrepared ? 1 : 0;
    status = objc::prepareImage(prepared.image, prepared.objectiveC);
    if (!status) {
        return status;
    }
    for (auto& [installName, library] : libraries) {
        (void)installName;
        prepared.retainedRuntimeObjects.push_back(std::move(library));
    }
    if (!prepared.isReadyForExecution()) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "application preparation did not reach executable state");
    }
    out = std::move(prepared);
    return core::Status::ok();
}

core::Status ApplicationRuntime::executeMain(const std::string& bundlePath,
                                             const std::vector<std::string>& arguments,
                                             ExecutionResult& out) const {
    return executeMainImpl(bundlePath, arguments, nullptr, true, out);
}

core::Status ApplicationRuntime::probeInitialization(
    const std::string& bundlePath, ExecutionResult& out) const {
    return executeMainImpl(bundlePath, {}, nullptr, false, out);
}

core::Status ApplicationRuntime::executeAOTImage(const std::string& bundlePath,
                                                 const std::string& aotImagePath,
                                                 const std::vector<std::string>& arguments,
                                                 ExecutionResult& out) const {
    return executeMainImpl(bundlePath, arguments, &aotImagePath, true, out);
}

ExecutionPlan ApplicationRuntime::planExecution(
    const compatibility::CompatibilityReport& report,
    const exec::ProviderRegistry& providers) const {
    ExecutionPlanner planner;
    return planner.plan(report.state, report.executionPreference, providers.snapshots());
}

core::Status ApplicationRuntime::executeMainImpl(const std::string& bundlePath,
                                                 const std::vector<std::string>& arguments,
                                                 const std::string* aotImagePath,
                                                 bool invokeMain,
                                                 ExecutionResult& out) const {
    emitInitializationTrace("process-start", "@main");
    LaunchPlan plan;
    auto status = preflightImpl(bundlePath, plan, !invokeMain);
    if (!status) {
        return status;
    }
    emitInitializationTrace(
        "application-info", {}, {}, {}, std::nullopt,
        plan.application.bundleIdentifier, plan.application.version);
    if (executionProvider_ == nullptr || !executionProvider_->isAvailable()) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "no native execution provider is available");
    }
    if (!executionProvider_->prepare() ||
        !executionProvider_->enableForProcess(getpid())) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "execution provider could not enable the current process");
    }
    const auto executionCapabilities = executionProvider_->capabilities();
    auto executableMemory = std::make_shared<exec::ExecutableMemory>();
    if (aotImagePath != nullptr) {
        aot::AOTImageBuilder builder;
        aot::AOTHeader describedHeader;
        std::vector<aot::AOTSegmentDescriptor> aotSegments;
        status = builder.describe(*aotImagePath, describedHeader, aotSegments);
        if (!status) {
            return status;
        }
        if (!executionCapabilities.fileBackedExec) {
            return core::Status::error(
                core::StatusCode::Unsupported,
                "the selected execution provider cannot run file-backed AOT images");
        }
        if (!plan.guestImages.empty()) {
            return core::Status::error(
                core::StatusCode::Unsupported,
                "AOT v2 currently requires a self-contained app without guest dylibs");
        }
        if (describedHeader.imageSize != plan.mappedImageSize) {
            return core::Status::error(
                core::StatusCode::IntegrityFailure,
                "AOT image layout does not match the selected application");
        }
        uint64_t preferredBaseAddress = std::numeric_limits<uint64_t>::max();
        for (const auto& segment : plan.mainImage.segments) {
            if (segment.virtualSize != 0 && segment.name != "__PAGEZERO") {
                preferredBaseAddress =
                    std::min(preferredBaseAddress, segment.virtualAddress);
            }
        }
        if (preferredBaseAddress == std::numeric_limits<uint64_t>::max() ||
            !plan.entryPointAddress.has_value() ||
            *plan.entryPointAddress < preferredBaseAddress ||
            describedHeader.entryPointAddress < describedHeader.baseAddress) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "AOT image has an invalid entry point");
        }
        const uint64_t expectedEntryOffset =
            *plan.entryPointAddress - preferredBaseAddress;
        const uint64_t aotEntryOffset = describedHeader.entryPointAddress != 0
            ? describedHeader.entryPointAddress - describedHeader.baseAddress
            : 0;
        if (expectedEntryOffset != aotEntryOffset) {
            return core::Status::error(
                core::StatusCode::IntegrityFailure,
                "AOT entry point does not match the selected application");
        }
        status = executableMemory->allocateFromFile(
            static_cast<size_t>(describedHeader.imageSize), aotImagePath->c_str(),
            describedHeader.payloadOffset);
        if (!status) {
            return status;
        }
    } else {
        status = executableMemory->allocate(plan.mappedImageSize, executionCapabilities);
        if (!status) {
            return status;
        }
    }
    std::vector<std::shared_ptr<exec::ExecutableMemory>> guestMemories;
    std::unordered_map<std::string, uint64_t> guestLoadAddresses;
    guestMemories.reserve(plan.guestImages.size());
    for (const auto& guestPlan : plan.guestImages) {
        auto guestMemory = std::make_shared<exec::ExecutableMemory>();
        status = guestMemory->allocate(guestPlan.mappedImageSize, executionCapabilities);
        if (!status) {
            return status;
        }
        guestLoadAddresses.emplace(guestPlan.path, guestMemory->baseAddress());
        guestMemories.push_back(std::move(guestMemory));
    }
    PreparedApplication prepared;
    status = prepareAtAddresses(bundlePath, executableMemory->baseAddress(),
                                guestLoadAddresses, prepared, !invokeMain);
    if (!status) {
        return status;
    }
    for (size_t index = 0; index < prepared.guestImages.size(); ++index) {
        status = guestMemories[index]->installAndProtect(prepared.guestImages[index].image);
        if (!status) {
            return status;
        }
    }
    if (aotImagePath != nullptr) {
        status = executableMemory->installAOTDataAndProtect(prepared.image);
    } else {
        status = executableMemory->installAndProtect(prepared.image);
    }
    if (!status) {
        return status;
    }
    if (executionCapabilities.scriptedRegions) {
        exec::detachScriptedRegions();
    }
    std::vector<std::shared_ptr<exec::ExecutableMemory>> retainedMemories;
    retainedMemories.reserve(guestMemories.size() + 1);
    retainedMemories.insert(retainedMemories.end(), guestMemories.begin(),
                            guestMemories.end());
    retainedMemories.push_back(executableMemory);
    retainExecution(std::move(retainedMemories),
                    std::move(prepared.retainedRuntimeObjects));

    // From this point forward Objective-C +load methods, native initializers,
    // guest main and worker threads need one runner-scoped virtual namespace.
    xpc::ScopedGuestIPCBridge guestIPC(xpc::defaultGuestIPCBridge());

    size_t unwindImageCount = 0;
    for (const auto& guest : prepared.guestImages) {
        bool registered = false;
        status = registerGuestUnwindInfo(guest.image, registered);
        if (!status) {
            return status;
        }
        unwindImageCount += registered ? 1 : 0;
    }
    bool mainUnwindRegistered = false;
    status = registerGuestUnwindInfo(prepared.image, mainUnwindRegistered);
    if (!status) {
        return status;
    }
    unwindImageCount += mainUnwindRegistered ? 1 : 0;
    for (auto& guest : prepared.guestImages) {
        status = objc::registerImage(guest.image, guest.objectiveC);
        if (!status) {
            return status;
        }
    }
    status = objc::registerImage(prepared.image, prepared.objectiveC);
    if (!status) {
        return status;
    }
    std::vector<std::string> ownedArguments;
    ownedArguments.reserve(arguments.size() + 1);
    ownedArguments.push_back(prepared.plan.application.executablePath);
    ownedArguments.insert(ownedArguments.end(), arguments.begin(), arguments.end());
    std::vector<char*> argumentPointers;
    std::vector<const char*> initializerArgumentPointers;
    argumentPointers.reserve(ownedArguments.size() + 1);
    initializerArgumentPointers.reserve(ownedArguments.size() + 1);
    for (auto& argument : ownedArguments) {
        argumentPointers.push_back(argument.data());
        initializerArgumentPointers.push_back(argument.c_str());
    }
    argumentPointers.push_back(nullptr);
    initializerArgumentPointers.push_back(nullptr);
    const char** initializerArguments = initializerArgumentPointers.data();
    std::vector<const char*> initializerEnvironmentPointers;
    for (char** entry = environ; entry != nullptr && *entry != nullptr; ++entry) {
        initializerEnvironmentPointers.push_back(*entry);
    }
    initializerEnvironmentPointers.push_back(nullptr);
    const char** initializerEnvironment = initializerEnvironmentPointers.data();
    std::string programName =
        std::filesystem::path(prepared.plan.application.executablePath)
            .filename()
            .string();
    const char* programNamePointer = programName.c_str();
    std::string executableApple =
        "executable_path=" + prepared.plan.application.executablePath;
    const char* appleValues[]{executableApple.c_str(), nullptr};
    int initializerArgumentCount = static_cast<int>(ownedArguments.size());
    GuestProgramVariables programVariables{
        reinterpret_cast<const void*>(prepared.image.loadAddress()),
        &initializerArgumentCount, &initializerArguments,
        &initializerEnvironment, &programNamePointer};
    const GuestInitializerContext initializerContext{
        initializerArgumentCount, initializerArguments,
        initializerEnvironment, appleValues, &programVariables};
    status = foundation::FoundationOverlay::setGuestMainBundle(
        prepared.plan.application.bundlePath);
    if (!status) {
        return status;
    }
    status = foundation::FoundationOverlay::setGuestProcessArguments(ownedArguments);
    if (!status) {
        return status;
    }
    if (!prepared.image.entryPointAddress().has_value()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "prepared image has no callable entry point");
    }

    size_t initializerCount = 0;
    size_t terminatorCount = 0;
    for (const auto& guest : prepared.guestImages) {
        size_t guestInitializerCount = 0;
        status = runInitializers(guest.image, guest.plan.path, initializerContext,
                                 guestInitializerCount);
        if (!status) {
            return status;
        }
        initializerCount += guestInitializerCount;
        size_t guestTerminatorCount = 0;
        status = registerTerminators(guest.image, guestTerminatorCount);
        if (!status) {
            return status;
        }
        terminatorCount += guestTerminatorCount;
    }
    size_t mainInitializerCount = 0;
    status = runInitializers(prepared.image, "@main", initializerContext,
                             mainInitializerCount);
    if (!status) {
        return status;
    }
    initializerCount += mainInitializerCount;
    size_t mainTerminatorCount = 0;
    status = registerTerminators(prepared.image, mainTerminatorCount);
    if (!status) {
        return status;
    }
    terminatorCount += mainTerminatorCount;

    int exitCode = 0;
    if (invokeMain) {
        using MainFunction = int (*)(int, char**, char**, const char* const*);
        const auto mainFunction =
            reinterpret_cast<MainFunction>(*prepared.image.entryPointAddress());
        emitInitializationTrace("guest-main", "@main");
        exitCode = mainFunction(
            static_cast<int>(ownedArguments.size()), argumentPointers.data(),
            environ, appleValues);
        emitInitializationTrace("main-return", "@main");
    } else {
        emitInitializationTrace("probe-complete", "@main");
    }
    ExecutionResult result;
    result.plan = std::move(prepared.plan);
    result.fixupCount = prepared.fixups.fixups.size();
    result.initializerCount = initializerCount;
    result.terminatorCount = terminatorCount;
    result.threadLocalImageCount = prepared.threadLocalImageCount;
    result.unwindImageCount = unwindImageCount;
    result.selectorCount = prepared.objectiveC.selectorsRegistered;
    result.objectiveCClassCount = prepared.objectiveC.classesRegistered;
    result.objectiveCCategoryCount = prepared.objectiveC.categoriesRegistered;
    result.objectiveCProtocolCount = prepared.objectiveC.protocolsRegistered;
    result.objectiveCProtocolMethodCount = prepared.objectiveC.protocolMethodsRegistered;
    result.objectiveCMethodCount = prepared.objectiveC.methodsRegistered;
    result.objectiveCIvarCount = prepared.objectiveC.ivarsRegistered;
    result.objectiveCLoadMethodCount = prepared.objectiveC.loadMethodsInvoked;
    result.guestImageCount = prepared.guestImages.size();
    for (const auto& guest : prepared.guestImages) {
        result.fixupCount += guest.fixups.fixups.size();
        result.selectorCount += guest.objectiveC.selectorsRegistered;
        result.objectiveCClassCount += guest.objectiveC.classesRegistered;
        result.objectiveCCategoryCount += guest.objectiveC.categoriesRegistered;
        result.objectiveCProtocolCount += guest.objectiveC.protocolsRegistered;
        result.objectiveCProtocolMethodCount +=
            guest.objectiveC.protocolMethodsRegistered;
        result.objectiveCMethodCount += guest.objectiveC.methodsRegistered;
        result.objectiveCIvarCount += guest.objectiveC.ivarsRegistered;
        result.objectiveCLoadMethodCount += guest.objectiveC.loadMethodsInvoked;
    }
    result.imageRetainedForProcessLifetime = true;
    result.exitCode = exitCode;
    out = std::move(result);
    return core::Status::ok();
}

void ApplicationRuntime::addRoute(const std::string& installName, routing::Route route) {
    router_.addRoute(installName, std::move(route));
}

void ApplicationRuntime::registerCompatibilitySymbol(std::string_view symbolName,
                                                     uint64_t address) {
    compatibilitySymbols_[std::string(symbolName)] = address;
}

}  // namespace mosaic::runtime
