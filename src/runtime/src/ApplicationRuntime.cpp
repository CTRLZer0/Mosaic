#include <mosaic/runtime/ApplicationRuntime.h>

#include <dlfcn.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

#include <mosaic/exec/NativeJITProvider.h>

namespace mosaic::runtime {

namespace {

constexpr std::array<std::string_view, 9> kForwardedFrameworks{
    "Foundation", "CoreFoundation", "CoreGraphics", "QuartzCore", "Metal",
    "Security",   "Network",        "CFNetwork",     "AVFoundation",
};
constexpr uint32_t kSectionTypeMask = 0xff;
constexpr uint32_t kModuleInitializerPointers = 0x9;
constexpr uint32_t kInitializerOffsets = 0x16;

struct RetainedExecution {
    std::shared_ptr<exec::ExecutableMemory> memory;
    std::vector<std::shared_ptr<void>> libraries;
};

void retainExecution(std::shared_ptr<exec::ExecutableMemory> memory,
                     std::vector<std::shared_ptr<void>> libraries) {
    static auto* mutex = new std::mutex;
    static auto* executions = new std::vector<RetainedExecution>;
    std::lock_guard lock(*mutex);
    executions->push_back({std::move(memory), std::move(libraries)});
}

std::string frameworkInstallName(std::string_view framework) {
    return "/System/Library/Frameworks/" + std::string(framework) + ".framework/" +
           std::string(framework);
}

core::Status runInitializers(const loader::MappedImage& image, size_t& initializerCount) {
    initializerCount = 0;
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
                using InitializerFunction = void (*)();
                reinterpret_cast<InitializerFunction>(initializerAddress)();
                ++initializerCount;
            }
        }
    }
    return core::Status::ok();
}

}  // namespace

bool LaunchPlan::isReady() const {
    return mainImage.type == loader::ImageType::Executable &&
           mainImage.entryPointOffset.has_value() && codeSignatureValid &&
           mappedImageSize != 0 && entryPointAddress.has_value() &&
           std::none_of(dependencies.begin(), dependencies.end(), [](const auto& dependency) {
               return dependency.disposition == DependencyDisposition::Unresolved;
           });
}

bool PreparedApplication::isReadyForExecution() const {
    return plan.isReady() && fixups.present && fixups.applied;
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
    for (const auto framework : kForwardedFrameworks) {
        const auto installName = frameworkInstallName(framework);
        router_.addRoute(installName, {installName, true});
    }
}

core::Status ApplicationRuntime::preflight(const std::string& bundlePath, LaunchPlan& out) const {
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
        return status;
    }
    plan.codeSignatureValid = signature.codeSlotsValid;
    if (!signature.codeDirectories.empty()) {
        const auto& directory = signature.codeDirectories.front();
        plan.cdHash = directory.cdHash;
        plan.adHocSignature = directory.adHoc;
    }

    loader::MappedImage mappedImage;
    status = loader_.materializeImage(plan.application.executablePath, 0, mappedImage);
    if (!status) {
        return status;
    }
    plan.mappedImageSize = mappedImage.bytes().size();
    plan.entryPointAddress = mappedImage.entryPointAddress();

    for (const auto& installName : plan.mainImage.dependencies) {
        DependencyPlan dependency;
        dependency.installName = installName;
        if (const auto route = router_.resolve(installName)) {
            dependency.targetInstallName = route->targetInstallName;
            dependency.disposition = route->forwardsToHost
                                         ? DependencyDisposition::HostForward
                                         : DependencyDisposition::CompatibilityLayer;
        }
        plan.dependencies.push_back(std::move(dependency));
    }
    out = std::move(plan);
    return core::Status::ok();
}

core::Status ApplicationRuntime::prepare(const std::string& bundlePath, uint64_t loadAddress,
                                         PreparedApplication& out) const {
    PreparedApplication prepared;
    auto status = preflight(bundlePath, prepared.plan);
    if (!status) {
        return status;
    }
    if (!prepared.plan.mainImage.chainedFixups.has_value()) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "legacy dyld relocation opcodes are not implemented");
    }
    status = loader_.materializeImage(prepared.plan.application.executablePath, loadAddress,
                                      prepared.image);
    if (!status) {
        return status;
    }

    const bool usesAppKitCompatibility =
        std::any_of(prepared.plan.dependencies.begin(), prepared.plan.dependencies.end(),
                    [](const auto& dependency) {
                        return dependency.disposition ==
                                   DependencyDisposition::CompatibilityLayer &&
                               dependency.targetInstallName == "@mosaic/AppKit";
                    });
    if (usesAppKitCompatibility) {
        status = appKit_.initializeRuntime();
        if (!status) {
            return status;
        }
    }

    std::unordered_map<std::string, std::shared_ptr<void>> libraries;
    const loader::SymbolResolver resolver =
        [this, &prepared, &libraries](const loader::ImportedSymbol& imported)
        -> std::optional<uint64_t> {
        if (const auto registered = compatibilitySymbols_.find(imported.name);
            registered != compatibilitySymbols_.end()) {
            return registered->second;
        }
        if (const auto appKitSymbol = appKit_.symbolAddressFor(imported.name);
            appKitSymbol.has_value()) {
            return appKitSymbol;
        }

        void* handle = RTLD_DEFAULT;
        if (imported.libraryOrdinal > 0) {
            const auto dependencyIndex = static_cast<size_t>(imported.libraryOrdinal - 1);
            if (dependencyIndex >= prepared.plan.mainImage.dependencies.size()) {
                return std::nullopt;
            }
            const auto& installName = prepared.plan.mainImage.dependencies[dependencyIndex];
            const auto route = router_.resolve(installName);
            if (!route.has_value() || !route->forwardsToHost) {
                return std::nullopt;
            }
            auto library = libraries.find(route->targetInstallName);
            if (library == libraries.end()) {
                void* opened = dlopen(route->targetInstallName.c_str(), RTLD_LAZY | RTLD_LOCAL);
                if (opened == nullptr) {
                    return std::nullopt;
                }
                auto retained = std::shared_ptr<void>(opened, [](void* value) {
                    if (value != nullptr) {
                        dlclose(value);
                    }
                });
                library = libraries.emplace(route->targetInstallName, std::move(retained)).first;
            }
            handle = library->second.get();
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
    };

    status = chainedFixups_.apply(prepared.plan.application.executablePath, prepared.image,
                                  resolver, prepared.fixups);
    if (!status) {
        return status;
    }
    status = objc::prepareImage(prepared.image, prepared.objectiveC);
    if (!status) {
        return status;
    }
    for (auto& [installName, library] : libraries) {
        (void)installName;
        prepared.retainedLibraries.push_back(std::move(library));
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
    LaunchPlan plan;
    auto status = preflight(bundlePath, plan);
    if (!status) {
        return status;
    }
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
    status = executableMemory->allocate(plan.mappedImageSize, executionCapabilities);
    if (!status) {
        return status;
    }
    PreparedApplication prepared;
    status = prepare(bundlePath, executableMemory->baseAddress(), prepared);
    if (!status) {
        return status;
    }
    status = executableMemory->installAndProtect(prepared.image);
    if (!status) {
        return status;
    }
    status = objc::registerImage(prepared.image, prepared.objectiveC);
    if (!status) {
        return status;
    }
    retainExecution(executableMemory, std::move(prepared.retainedLibraries));
    if (!prepared.image.entryPointAddress().has_value()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "prepared image has no callable entry point");
    }

    size_t initializerCount = 0;
    status = runInitializers(prepared.image, initializerCount);
    if (!status) {
        return status;
    }

    std::vector<std::string> ownedArguments;
    ownedArguments.reserve(arguments.size() + 1);
    ownedArguments.push_back(prepared.plan.application.executablePath);
    ownedArguments.insert(ownedArguments.end(), arguments.begin(), arguments.end());
    std::vector<char*> argumentPointers;
    argumentPointers.reserve(ownedArguments.size() + 1);
    for (auto& argument : ownedArguments) {
        argumentPointers.push_back(argument.data());
    }
    argumentPointers.push_back(nullptr);

    using MainFunction = int (*)(int, char**);
    const auto mainFunction =
        reinterpret_cast<MainFunction>(*prepared.image.entryPointAddress());
    const int exitCode = mainFunction(static_cast<int>(ownedArguments.size()),
                                      argumentPointers.data());
    ExecutionResult result;
    result.plan = std::move(prepared.plan);
    result.fixupCount = prepared.fixups.fixups.size();
    result.initializerCount = initializerCount;
    result.selectorCount = prepared.objectiveC.selectorsRegistered;
    result.objectiveCClassCount = prepared.objectiveC.classesRegistered;
    result.objectiveCCategoryCount = prepared.objectiveC.categoriesRegistered;
    result.objectiveCProtocolCount = prepared.objectiveC.protocolsRegistered;
    result.objectiveCProtocolMethodCount = prepared.objectiveC.protocolMethodsRegistered;
    result.objectiveCMethodCount = prepared.objectiveC.methodsRegistered;
    result.objectiveCIvarCount = prepared.objectiveC.ivarsRegistered;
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
