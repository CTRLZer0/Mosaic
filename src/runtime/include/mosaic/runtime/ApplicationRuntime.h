#pragma once

#include <optional>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <mosaic/appkit/AppKitCompat.h>
#include <mosaic/compatibility/CompatibilityAnalyzer.h>
#include <mosaic/compatibility/SemanticContract.h>
#include <mosaic/compatibility/ShimRegistry.h>
#include <mosaic/core/Status.h>
#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/exec/ExecutableMemory.h>
#include <mosaic/exec/ExecutionProvider.h>
#include <mosaic/exec/ProviderRegistry.h>
#include <mosaic/loader/ChainedFixups.h>
#include <mosaic/loader/CodeSignature.h>
#include <mosaic/loader/MachOLoader.h>
#include <mosaic/loader/LegacyDyldFixups.h>
#include <mosaic/loader/MappedImage.h>
#include <mosaic/loader/SharedCacheImports.h>
#include <mosaic/loader/SharedCacheRelocation.h>
#include <mosaic/objc/RuntimeBridge.h>
#include <mosaic/process/ApplicationBundle.h>
#include <mosaic/routing/FrameworkRouter.h>
#include <mosaic/runtime/ExecutionPlanner.h>
#include <mosaic/runtime/SwiftUIBootstrap.h>

namespace mosaic::runtime {

namespace detail { struct DynamicGuestExecutionState; }

enum class DependencyDisposition {
    HostForward,
    CompatibilityLayer,
    GuestImage,
    WeakMissing,
    Unresolved,
};

struct DependencyPlan {
    std::string installName;
    std::string targetInstallName;
    DependencyDisposition disposition = DependencyDisposition::Unresolved;
    /// Guest images re-exported by a compatibility provider (for example
    /// Foundation's Swift overlay). Their exports are part of the provider's
    /// guest-visible surface and are searched after typed provider symbols.
    std::vector<std::string> reexportedImagePaths;
};

struct GuestImagePlan {
    std::string path;
    loader::ImageInfo image;
    std::vector<DependencyPlan> dependencies;
    uint64_t mappedImageSize = 0;
    bool codeSignatureValid = false;
    bool codeSignatureAccepted = false;
};

struct LaunchPlan {
    process::ApplicationInfo application;
    loader::ImageInfo mainImage;
    std::vector<DependencyPlan> dependencies;
    std::vector<GuestImagePlan> guestImages;
    std::string cdHash;
    uint64_t mappedImageSize = 0;
    std::optional<uint64_t> entryPointAddress;
    bool codeSignatureValid = false;
    bool codeSignatureAccepted = false;
    bool adHocSignature = false;

    bool isReady() const;
};

struct PreparedGuestImage {
    GuestImagePlan plan;
    loader::MappedImage image;
    loader::ChainedFixupsInfo fixups;
    objc::ObjectiveCImageInfo objectiveC;
};

struct PreparedApplication {
    LaunchPlan plan;
    loader::MappedImage image;
    loader::ChainedFixupsInfo fixups;
    objc::ObjectiveCImageInfo objectiveC;
    std::vector<PreparedGuestImage> guestImages;
    std::vector<std::shared_ptr<void>> retainedRuntimeObjects;
    size_t threadLocalImageCount = 0;

    bool isReadyForExecution() const;
};

struct ExecutionResult {
    LaunchPlan plan;
    size_t fixupCount = 0;
    size_t initializerCount = 0;
    size_t terminatorCount = 0;
    size_t threadLocalImageCount = 0;
    size_t unwindImageCount = 0;
    size_t selectorCount = 0;
    size_t objectiveCClassCount = 0;
    size_t objectiveCCategoryCount = 0;
    size_t objectiveCProtocolCount = 0;
    size_t objectiveCProtocolMethodCount = 0;
    size_t objectiveCMethodCount = 0;
    size_t objectiveCIvarCount = 0;
    size_t objectiveCLoadMethodCount = 0;
    size_t guestImageCount = 0;
    bool imageRetainedForProcessLifetime = false;
    int exitCode = 0;
};

struct SwiftUISemanticConfiguration {
    size_t registeredSymbols = 0;
    size_t skippedUnverified = 0;
    size_t skippedUnsupported = 0;
};

class ApplicationRuntime {
public:
    ApplicationRuntime();
    explicit ApplicationRuntime(std::shared_ptr<exec::ExecutionProvider> executionProvider);
    ApplicationRuntime(
        std::shared_ptr<exec::ExecutionProvider> executionProvider,
        std::shared_ptr<const loader::ProtectedImageMaterializer> protectedImageMaterializer);

    core::Status preflight(const std::string& bundlePath, LaunchPlan& out) const;
    core::Status prepare(const std::string& bundlePath, uint64_t loadAddress,
                         PreparedApplication& out) const;
    core::Status executeMain(const std::string& bundlePath,
                             const std::vector<std::string>& arguments,
                             ExecutionResult& out) const;
    /// Execute an explicitly user-imported guest while still reporting a
    /// stale or absent guest CodeDirectory as unverified rather than valid.
    core::Status executeImportedGuest(const std::string& bundlePath,
                                      const std::vector<std::string>& arguments,
                                      ExecutionResult& out) const;
    /// Execute the compatibility-relevant initialization path and stop before
    /// LC_MAIN. Intended for corpus learning without running application logic.
    core::Status probeInitialization(const std::string& bundlePath,
                                     ExecutionResult& out) const;
    core::Status executeAOTImage(const std::string& bundlePath,
                                 const std::string& aotImagePath,
                                 const std::vector<std::string>& arguments,
                                 ExecutionResult& out) const;

    /// Resolve the execution policy for an inspected application. Keeping
    /// this bridge in the runtime ensures frontends consume the same planner
    /// policy as the native launch path.
    ExecutionPlan planExecution(
        const compatibility::CompatibilityReport& report,
        const exec::ProviderRegistry& providers,
        const compatibility::ProcessBackendCapabilities& processCapabilities = {}) const;

    /// Resolve SwiftUI bootstrap through the same report and ShimRegistry used
    /// by compatibility analysis and Mach-O rewriting. Frontends therefore do
    /// not need a second SwiftUI policy implementation.
    SwiftUIBootstrapPlan planSwiftUIBootstrap(
        const compatibility::CompatibilityReport& report,
        const compatibility::ShimRegistry& registry,
        const SwiftUIBootstrapCapabilities& capabilities = {}) const {
        return SwiftUIBootstrapPlanner().plan(report.swiftRuntime, registry, capabilities);
    }

    void addRoute(const std::string& installName, routing::Route route);
    void registerCompatibilitySymbol(std::string_view symbolName, uint64_t address);
    void registerCompatibilityDataSymbol(
        std::string_view symbolName, uint64_t address, size_t size,
        exec::GuestMemoryAccess access = exec::GuestMemoryAccess::Read);
    void registerCompatibilityHostCall(
        std::string_view symbolName, exec::AArch64HostCallHandler handler);
    void registerCompatibilityHostCall(
        std::string_view symbolName, const exec::TranslatedBridgeABI& abi,
        exec::AArch64TypedHostCallHandler handler, uint64_t nativeAddress = 0);

    /// Materialize verified Swift/SwiftUI contracts into the existing
    /// compatibilitySymbols_ channel consumed by the Mach-O fixup resolver.
    /// No second symbol resolver is introduced.
    core::Status configureSwiftUISemantics(
        const compatibility::SemanticContractRegistry& registry,
        SwiftUISemanticConfiguration* out = nullptr);
    std::optional<uint64_t> compatibilitySymbolAddressFor(
        std::string_view symbolName) const;

private:
    struct CompatibilityDataSymbol {
        uint64_t address = 0;
        size_t size = 0;
        exec::GuestMemoryAccess access = exec::GuestMemoryAccess::Read;
    };

    struct CompatibilityHostCall {
        exec::TranslatedBridgeABI abi;
        exec::AArch64TypedHostCallHandler handler;
        uint64_t nativeAddress = 0;
        bool legacyGprOnly = false;
        bool tailCall = false;
    };

    using GuestExportTable =
        std::unordered_map<std::string,
            std::unordered_map<std::string, uint64_t>>;

    struct SymbolResolverContext {
        std::unordered_map<std::string, std::shared_ptr<void>> libraries;
        GuestExportTable guestExports;
        std::set<std::string> tracedProviders;
        std::optional<core::Status> bridgeFailure;
        exec::AArch64HostCallBridge* translatedBridge = nullptr;
        std::shared_ptr<void> platformSystemProviderState;
    };

    core::Status preflightImpl(const std::string& bundlePath, LaunchPlan& out,
                               bool allowUnverifiedSignatures) const;
    core::Status populateGuestExports(
        const std::vector<PreparedGuestImage>& images,
        SymbolResolverContext& context) const;
    // The image path is carried into the resolver so a binding failure names
    // the importing image, not only the dlopen target that triggered it.
    loader::SymbolResolver makeSymbolResolver(
        std::string imagePath,
        const std::vector<DependencyPlan>& dependencies,
        SymbolResolverContext& context) const;
    core::Status applyImageFixups(
        const std::string& path, loader::MappedImage& image,
        const loader::SymbolResolver& resolver,
        loader::ChainedFixupsInfo& fixups,
        const loader::SharedCacheGuestImageResolver& sharedCacheGuestResolver) const;
    core::Status prepareAtAddresses(
        const std::string& bundlePath, uint64_t loadAddress,
        const std::unordered_map<std::string, uint64_t>& guestLoadAddresses,
        PreparedApplication& out, bool allowUnverifiedSignatures = false,
        exec::AArch64HostCallBridge* translatedBridge = nullptr,
        std::shared_ptr<void> platformSystemProviderState = {}) const;
    core::Status executeMainImpl(const std::string& bundlePath,
                                 const std::vector<std::string>& arguments,
                                 const std::string* aotImagePath,
                                 bool invokeMain,
                                 ExecutionResult& out,
                                 bool allowImportedGuestSignatures = false) const;
    core::Status initializeDynamicGuestState(
        const PreparedApplication& prepared,
        const exec::JITCapabilities& capabilities,
        exec::AArch64HostCallBridge* bridge,
        std::shared_ptr<void> platformSystemProviderState,
        detail::DynamicGuestExecutionState& state) const;
    core::Status faultInDynamicGuestImage(
        detail::DynamicGuestExecutionState& state,
        exec::AArch64GuestServiceCallFrame& frame,
        uint64_t callerAddress, std::string_view requestedInstallName,
        uint64_t mode, uint64_t& handle, bool allowExecutableRoot = false,
        uint64_t* executableEntryPoint = nullptr) const;
    core::Status resolveDynamicGuestSymbol(
        detail::DynamicGuestExecutionState& state,
        exec::AArch64GuestServiceCallFrame& frame, uint64_t handle,
        std::string_view symbol, uint64_t& address) const;
    core::Status closeDynamicGuestImage(
        detail::DynamicGuestExecutionState& state, uint64_t handle) const;

    process::ApplicationBundle bundleInspector_;
    loader::MachOLoader loader_;
    loader::CodeSignatureVerifier signatureVerifier_;
    loader::ChainedFixups chainedFixups_;
    loader::LegacyDyldFixups legacyDyldFixups_;
    loader::SharedCacheImports sharedCacheImports_;
    loader::SharedCacheRelocation sharedCacheRelocation_;
#if defined(_WIN32)
    compatibility::ShimRegistry shimRegistry_;
#endif
    routing::FrameworkRouter router_;
    appkit::AppKitCompat appKit_;
    std::shared_ptr<exec::ExecutionProvider> executionProvider_;
    std::shared_ptr<const loader::ProtectedImageMaterializer> protectedImageMaterializer_;
    std::unordered_map<std::string, uint64_t> compatibilitySymbols_;
    std::unordered_map<std::string, CompatibilityDataSymbol> compatibilityDataSymbols_;
    std::unordered_map<std::string, CompatibilityHostCall> compatibilityHostCalls_;
    std::vector<std::shared_ptr<void>> semanticRuntimeLibraries_;
};

}  // namespace mosaic::runtime
