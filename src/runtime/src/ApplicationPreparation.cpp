// Mosaic — application image preparation, symbol resolution and fixups.
// SPDX-License-Identifier: AGPL-3.0-only
#include <mosaic/runtime/ApplicationRuntime.h>
#include <mosaic/exec/PointerAuthentication.h>

#include <dlfcn.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>

#if defined(_MSC_VER)
#include <intrin.h>
#pragma intrinsic(_ReturnAddress)
#endif

#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <dirent.h>
#include <sys/utsname.h>
#include <unistd.h>
#endif

#include "ApplicationRuntimeTrace.h"
#include "ThreadLocalVariables.h"
#if defined(_WIN32)
#include "windows/Win32FoundationProvider.h"
#include "windows/Win32CoreServicesProvider.h"
#include "windows/Win32CoreGraphicsProvider.h"
#include "windows/Win32SecurityProvider.h"
#include "windows/Win32CGLProvider.h"
#include "windows/Win32OpenGLProvider.h"
#include "windows/Win32TextInputSourcesProvider.h"
#include "windows/Win32ImageIOProvider.h"
#include "windows/Win32CFNetworkProvider.h"
#include "windows/Win32SystemConfigurationProvider.h"
#include "windows/Win32CoreTextProvider.h"
#include "windows/Win32QuartzCoreProvider.h"
#include "windows/Win32MetalProvider.h"
#include "windows/Win32UniformTypeIdentifiersProvider.h"
#include "windows/Win32IOKitProvider.h"
#include "windows/Win32AppleFrameworkSupportProvider.h"
#include "windows/Win32PrintCoreProvider.h"
#include "windows/Win32CUPSProvider.h"
#include "windows/Win32LibObjCProvider.h"
#include "windows/Win32LibSystemProvider.h"
#include "windows/Win32PackageKitProvider.h"
#include "windows/Win32DVTSystemPrerequisitesProvider.h"
#include "windows/Win32LibCxxProvider.h"
#include "windows/Win32AppKitCompatProvider.h"
#include "windows/Win32SwiftUICompatProvider.h"
#endif

namespace mosaic::runtime {
namespace {

using detail::emitInitializationTrace;
using detail::initializationTraceEnabled;

[[noreturn]] void legacyDyldStubBinderSentinel() {
    std::abort();
}

bool guestTerminationTraceEnabled() {
    const char* value = std::getenv("MOSAIC_TRACE_GUEST_TERMINATION");
    return value != nullptr && value[0] != '\0' && std::strcmp(value, "0") != 0;
}

void* callerReturnAddress() noexcept {
#if defined(_MSC_VER)
    return _ReturnAddress();
#elif defined(__clang__) || defined(__GNUC__)
    return __builtin_return_address(0);
#else
    return nullptr;
#endif
}

[[noreturn]] void tracedGuestExit(int status) {
    void* returnAddress = callerReturnAddress();
    std::fprintf(stderr,
                 "[MosaicTermination] api=exit status=%d return=%p\n",
                 status, returnAddress);
    std::fflush(stderr);
    std::exit(status);
}

#if defined(__APPLE__)
char* tracedGuestGetenv(const char* name) {
    char* value = std::getenv(name);
    std::fprintf(stderr, "[MosaicGuestProbe] getenv name=%s value=%s\n",
                 name != nullptr ? name : "<null>", value != nullptr ? value : "<null>");
    std::fflush(stderr);
    return value;
}

int tracedGuestUname(struct utsname* value) {
    const int result = ::uname(value);
    std::fprintf(stderr,
                 "[MosaicGuestProbe] uname rc=%d sys=%s release=%s version=%s machine=%s\n",
                 result,
                 result == 0 ? value->sysname : "?",
                 result == 0 ? value->release : "?",
                 result == 0 ? value->version : "?",
                 result == 0 ? value->machine : "?");
    std::fflush(stderr);
    return result;
}

ssize_t tracedGuestReadlink(const char* path, char* buffer, size_t size) {
    const ssize_t result = ::readlink(path, buffer, size);
    std::string target;
    if (result > 0 && buffer != nullptr) target.assign(buffer, static_cast<size_t>(result));
    std::fprintf(stderr, "[MosaicGuestProbe] readlink path=%s rc=%zd target=%s\n",
                 path != nullptr ? path : "<null>", result,
                 target.empty() ? "<none>" : target.c_str());
    std::fflush(stderr);
    return result;
}

void* tracedGuestDlsym(void* handle, const char* name) {
    void* result = ::dlsym(handle, name);
    std::fprintf(stderr, "[MosaicGuestProbe] dlsym name=%s result=%p\n",
                 name != nullptr ? name : "<null>", result);
    std::fflush(stderr);
    return result;
}

FILE* tracedGuestFopen(const char* path, const char* mode) {
    FILE* result = std::fopen(path, mode);
    std::fprintf(stderr, "[MosaicGuestProbe] fopen path=%s mode=%s result=%p\n",
                 path != nullptr ? path : "<null>", mode != nullptr ? mode : "<null>",
                 (void*)result);
    std::fflush(stderr);
    return result;
}

DIR* tracedGuestOpendir(const char* path) {
    DIR* result = ::opendir(path);
    std::fprintf(stderr, "[MosaicGuestProbe] opendir path=%s result=%p\n",
                 path != nullptr ? path : "<null>", (void*)result);
    std::fflush(stderr);
    return result;
}

CFBundleRef tracedGuestCFBundleGetMainBundle() {
    CFBundleRef bundle = CFBundleGetMainBundle();
    CFStringRef identifier = bundle != nullptr ? CFBundleGetIdentifier(bundle) : nullptr;
    char text[512] = {};
    if (identifier != nullptr) {
        CFStringGetCString(identifier, text, sizeof(text), kCFStringEncodingUTF8);
    }
    std::fprintf(stderr, "[MosaicGuestProbe] CFBundleGetMainBundle bundle=%p id=%s\n",
                 (void*)bundle, text[0] != '\0' ? text : "<none>");
    std::fflush(stderr);
    return bundle;
}
#endif

bool legacyGprHandlerSupports(const exec::TranslatedBridgeABI& abi) {
    if (abi.callingConvention == exec::TranslatedBridgeCallingConvention::Unspecified) {
        return true;
    }
    if (abi.runtimeSignature ||
        (abi.result != exec::TranslatedBridgeValueClass::GPR &&
         abi.result != exec::TranslatedBridgeValueClass::Void)) {
        return false;
    }
    for (size_t index = 0; index < abi.argumentCount; ++index) {
        if (abi.arguments[index] != exec::TranslatedBridgeValueClass::GPR) return false;
    }
    return true;
}

}  // namespace

core::Status ApplicationRuntime::prepare(const std::string& bundlePath, uint64_t loadAddress,
                                         PreparedApplication& out) const {
    return prepareAtAddresses(bundlePath, loadAddress, {}, out);
}

core::Status ApplicationRuntime::populateGuestExports(
    const std::vector<PreparedGuestImage>& images,
    SymbolResolverContext& context) const {
    for (const auto& guest : images) {
        auto& exports = context.guestExports[guest.plan.path];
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
        for (const auto& guest : images) {
            auto& exports = context.guestExports.at(guest.plan.path);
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
                const auto targetImage = context.guestExports.find(dependency.targetInstallName);
                if (targetImage == context.guestExports.end()) {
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
                const auto targetImage = context.guestExports.find(dependency.targetInstallName);
                if (targetImage == context.guestExports.end()) {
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

    return core::Status::ok();
}

namespace {

/// MOSAIC_IMPORT_AUDIT=<file> turns preparation into a closure-wide import
/// audit: every unresolved strong import is appended to <file> as one TSV
/// line (image, library, ordinal, symbol) and bound to 0 instead of stopping
/// at the first one. It exists for `mosaic-run --prepare --import-audit`,
/// which never runs guest code; an executing guest must not use it.
std::optional<std::string> importAuditPath() {
    const char* value = std::getenv("MOSAIC_IMPORT_AUDIT");
    if (value == nullptr || value[0] == '\0') return std::nullopt;
    return std::string(value);
}

/// Audit mode never executes guest code. A missing import still needs a
/// plausible non-zero target so signed chained-fixup addends cannot underflow
/// when the audit walks the rest of the image.
constexpr uint64_t kAuditUnresolvedAddress = 0x0000'4000'0000'0000ULL;

/// The audit file is a set of distinct unresolved imports, not a log: several
/// roots can reach the same image and one invocation plans the closure more
/// than once. Keeping the file open also matters for a full-closure audit,
/// which emits tens of thousands of rows.
class ImportAuditSink {
public:
    explicit ImportAuditSink(const std::string& path) {
        file_ = std::fopen(path.c_str(), "wb");
        if (file_ == nullptr) {
            std::fprintf(stderr, "[mosaic:audit] cannot open %s for writing\n",
                         path.c_str());
        }
    }
    ~ImportAuditSink() {
        if (file_ != nullptr) std::fclose(file_);
    }
    ImportAuditSink(const ImportAuditSink&) = delete;
    ImportAuditSink& operator=(const ImportAuditSink&) = delete;

    void append(const std::string& row) {
        std::lock_guard lock(mutex_);
        if (file_ == nullptr || !emitted_.insert(row).second) return;
        std::fwrite(row.data(), 1, row.size(), file_);
        // Flush per row so a crash still leaves the audit usable.
        std::fflush(file_);
    }

private:
    std::mutex mutex_;
    std::set<std::string> emitted_;
    FILE* file_ = nullptr;
};

loader::SymbolResolver auditingResolver(const std::string& image,
                                        const std::vector<DependencyPlan>& dependencies,
                                        loader::SymbolResolver inner,
                                        std::optional<core::Status>& bridgeFailure) {
    const auto auditPath = importAuditPath();
    if (!auditPath) return inner;
    return [image, &dependencies, inner = std::move(inner), path = *auditPath,
            &bridgeFailure](const loader::ImportedSymbol& imported) -> std::optional<uint64_t> {
        auto resolved = inner(imported);
        if (resolved.has_value() || imported.weakImport) return resolved;
        // The unresolved strong import has been recorded; clearing the
        // recorded bridge failure lets the audit walk the rest of the
        // closure instead of stopping at the first missing symbol.
        bridgeFailure.reset();
        std::string library = "<unknown>";
        std::string provider = library;
        if (imported.libraryOrdinal > 0 &&
            static_cast<size_t>(imported.libraryOrdinal) <= dependencies.size()) {
            const auto& dependency =
                dependencies[static_cast<size_t>(imported.libraryOrdinal) - 1];
            library = dependency.installName;
            if (!dependency.targetInstallName.empty()) {
                provider = dependency.targetInstallName;
            } else {
                provider = library;
            }
        } else if (imported.libraryOrdinal == 0) {
            library = "<self>";
            provider = library;
        } else if (imported.libraryOrdinal == -1) {
            library = "<main-executable>";
            provider = library;
        } else if (imported.libraryOrdinal == -2) {
            library = "<flat-lookup>";
            provider = library;
        }
        static ImportAuditSink sink(path);
        std::string row;
        row.reserve(image.size() + imported.name.size() + 64);
        row.append(image).append("\t")
            .append(library).append("\t")
            .append(std::to_string(imported.libraryOrdinal)).append("\t")
            .append(imported.name).append("\t")
            .append(provider).append("\n");
        sink.append(row);
        return std::optional<uint64_t>{kAuditUnresolvedAddress};
    };
}

}  // namespace

loader::SymbolResolver ApplicationRuntime::makeSymbolResolver(
    std::string imagePath,
    const std::vector<DependencyPlan>& dependencies,
    SymbolResolverContext& context) const {
        return loader::SymbolResolver(
            [this, &context, &dependencies, image = std::move(imagePath)](
                const loader::ImportedSymbol& imported) -> std::optional<uint64_t> {
                if (context.translatedBridge != nullptr) {
                    if (imported.name == "dyld_stub_binder" ||
                        imported.name == "_dyld_stub_binder") {
                        uint64_t guestAddress = 0;
                        const auto bridgeStatus = context.translatedBridge->bind(
                            imported.name,
                            [](auto&) {
                                return core::Status::error(
                                    core::StatusCode::Unsupported,
                                    "legacy dyld stub binder executed under ARM64 DBT");
                            },
                            guestAddress);
                        if (!bridgeStatus) context.bridgeFailure = bridgeStatus;
                        return bridgeStatus ? std::optional<uint64_t>(guestAddress)
                                            : std::nullopt;
                    }
                    if (const auto hostCall = compatibilityHostCalls_.find(imported.name);
                        hostCall != compatibilityHostCalls_.end()) {
                        if (hostCall->second.legacyGprOnly &&
                            !legacyGprHandlerSupports(hostCall->second.abi)) {
                            context.bridgeFailure = core::Status::error(
                                core::StatusCode::Unsupported,
                                "translated host symbol requires a typed ABI adapter: " +
                                    imported.name);
                            return std::nullopt;
                        }
                        uint64_t guestAddress = 0;
                        const auto bridgeStatus = hostCall->second.tailCall
                            ? context.translatedBridge->bindTailCall(
                                  imported.name, hostCall->second.abi,
                                  hostCall->second.handler, guestAddress)
                            : context.translatedBridge->bind(
                                  imported.name, hostCall->second.abi,
                                  hostCall->second.handler, guestAddress);
                        if (!bridgeStatus) context.bridgeFailure = bridgeStatus;
                        return bridgeStatus ? std::optional<uint64_t>(guestAddress)
                                            : std::nullopt;
                    }
                    if (const auto data = compatibilityDataSymbols_.find(imported.name);
                        data != compatibilityDataSymbols_.end()) {
                        return data->second.address;
                    }
                    if (compatibilitySymbols_.contains(imported.name)) {
                        if (!imported.weakImport) {
                            context.bridgeFailure = core::Status::error(
                                core::StatusCode::Unsupported,
                                "translated host symbol is untyped; register it as data or a host call: " +
                                    imported.name);
                        }
                        return std::nullopt;
                    }
                } else {
#if defined(__APPLE__)
                    if (guestTerminationTraceEnabled()) {
                        if (imported.name == "_exit")
                            return reinterpret_cast<uint64_t>(&tracedGuestExit);
                        if (imported.name == "_getenv")
                            return reinterpret_cast<uint64_t>(&tracedGuestGetenv);
                        if (imported.name == "_uname")
                            return reinterpret_cast<uint64_t>(&tracedGuestUname);
                        if (imported.name == "_readlink")
                            return reinterpret_cast<uint64_t>(&tracedGuestReadlink);
                        if (imported.name == "_dlsym")
                            return reinterpret_cast<uint64_t>(&tracedGuestDlsym);
                        if (imported.name == "_fopen")
                            return reinterpret_cast<uint64_t>(&tracedGuestFopen);
                        if (imported.name == "_opendir")
                            return reinterpret_cast<uint64_t>(&tracedGuestOpendir);
                        if (imported.name == "_CFBundleGetMainBundle")
                            return reinterpret_cast<uint64_t>(&tracedGuestCFBundleGetMainBundle);
                    }
#endif
                    if (imported.name == "dyld_stub_binder" ||
                        imported.name == "_dyld_stub_binder") {
                        return reinterpret_cast<uint64_t>(&legacyDyldStubBinderSentinel);
                    }
                    if (const auto hostCall = compatibilityHostCalls_.find(imported.name);
                        hostCall != compatibilityHostCalls_.end() &&
                        hostCall->second.nativeAddress != 0) {
                        return hostCall->second.nativeAddress;
                    }
                    if (const auto data = compatibilityDataSymbols_.find(imported.name);
                        data != compatibilityDataSymbols_.end()) {
                        return data->second.address;
                    }
                    if (const auto registered = compatibilitySymbols_.find(imported.name);
                        registered != compatibilitySymbols_.end()) {
                        return registered->second;
                    }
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
                        if (!provider.empty() && context.tracedProviders.emplace(provider).second) {
                            emitInitializationTrace(
                                "provider-first-bind", {}, provider, imported.name);
                        }
                    }
                    if (dependency.disposition == DependencyDisposition::GuestImage) {
                        const auto image = context.guestExports.find(dependency.targetInstallName);
                        if (image == context.guestExports.end()) {
                            return std::nullopt;
                        }
                        const auto symbol = image->second.find(imported.name);
                        if (symbol != image->second.end()) {
                            return std::optional<uint64_t>(symbol->second);
                        }
#if defined(_WIN32)
                        if (context.translatedBridge != nullptr &&
                            detail::isWin32SwiftCoreGraphicsOverlayInstallName(
                                dependency.targetInstallName)) {
                            uint64_t providerAddress = 0;
                            bool handled = false;
                            const auto providerStatus =
                                detail::bindWin32CoreGraphicsProviderSymbol(
                                    imported.name, *context.translatedBridge,
                                    providerAddress, handled);
                            if (!providerStatus) {
                                context.bridgeFailure = providerStatus;
                                return std::nullopt;
                            }
                            if (handled) return providerAddress;
                        }
                        if (context.translatedBridge != nullptr &&
                            detail::isWin32SwiftOverlayGuestImage(
                                dependency.targetInstallName)) {
                            uint64_t providerAddress = 0;
                            bool handled = false;
                            const auto providerStatus =
                                detail::bindWin32SwiftOverlayFallbackSymbol(
                                    imported.name, *context.translatedBridge,
                                    providerAddress, handled);
                            if (!providerStatus) {
                                context.bridgeFailure = providerStatus;
                                return std::nullopt;
                            }
                            if (handled) return providerAddress;
                        }
#endif
                        return std::nullopt;
                    }
                    if (dependency.disposition == DependencyDisposition::CompatibilityLayer) {
                        bool appKitProvider = dependency.targetInstallName == "@mosaic/AppKit";
#if defined(_WIN32)
                        if (!appKitProvider) {
                            const auto* descriptor = shimRegistry_.resolve("AppKit");
                            appKitProvider = descriptor != nullptr &&
                                dependency.targetInstallName == descriptor->runtimeInstallName;
                        }
#endif
                        if (appKitProvider) {
                            if (const auto appKitSymbol = appKit_.symbolAddressFor(imported.name);
                                appKitSymbol.has_value()) {
                                return appKitSymbol;
                            }
#if defined(_WIN32)
                            uint64_t providerAddress = 0;
                            bool handled = false;
                            const auto providerStatus = context.translatedBridge != nullptr
                                ? detail::bindWin32AppKitCompatProviderSymbol(
                                      imported.name, *context.translatedBridge,
                                      providerAddress, handled)
                                : detail::resolveWin32AppKitCompatProviderSymbol(
                                      imported.name, providerAddress, handled);
                            if (!providerStatus) {
                                context.bridgeFailure = providerStatus;
                                return std::nullopt;
                            }
                            if (handled) return providerAddress;
#endif
                        }
                    }
#if defined(_WIN32)
                    if (dependency.disposition == DependencyDisposition::CompatibilityLayer &&
                        detail::isWin32FoundationInstallName(dependency.targetInstallName)) {
                        uint64_t providerAddress = 0;
                        bool handled = false;
                        const auto providerStatus = context.translatedBridge != nullptr
                            ? detail::bindWin32FoundationProviderSymbol(
                                  imported.name, *context.translatedBridge,
                                  providerAddress, handled)
                            : detail::resolveWin32FoundationProviderSymbol(
                                  imported.name, providerAddress, handled);
                        if (!providerStatus) {
                            context.bridgeFailure = providerStatus;
                            return std::nullopt;
                        }
                        if (handled) return providerAddress;
                    }
                    if ((dependency.disposition == DependencyDisposition::CompatibilityLayer ||
                         dependency.disposition == DependencyDisposition::HostForward) &&
                        detail::isWin32TextInputSourcesInstallName(dependency.targetInstallName)) {
                        uint64_t providerAddress = 0;
                        bool handled = false;
                        const auto providerStatus = context.translatedBridge != nullptr
                            ? detail::bindWin32TextInputSourcesProviderSymbol(
                                  imported.name, *context.translatedBridge,
                                  providerAddress, handled)
                            : detail::resolveWin32TextInputSourcesProviderSymbol(
                                  imported.name, providerAddress, handled);
                        if (!providerStatus) { context.bridgeFailure = providerStatus; return std::nullopt; }
                        if (handled) return providerAddress;
                    }
                    if ((dependency.disposition == DependencyDisposition::CompatibilityLayer ||
                         dependency.disposition == DependencyDisposition::HostForward) &&
                        detail::isWin32ImageIOInstallName(dependency.targetInstallName)) {
                        uint64_t providerAddress = 0;
                        bool handled = false;
                        const auto providerStatus = context.translatedBridge != nullptr
                            ? detail::bindWin32ImageIOProviderSymbol(
                                  imported.name, *context.translatedBridge,
                                  providerAddress, handled)
                            : detail::resolveWin32ImageIOProviderSymbol(
                                  imported.name, providerAddress, handled);
                        if (!providerStatus) { context.bridgeFailure = providerStatus; return std::nullopt; }
                        if (handled) return providerAddress;
                    }
                    if ((dependency.disposition == DependencyDisposition::CompatibilityLayer ||
                         dependency.disposition == DependencyDisposition::HostForward) &&
                        detail::isWin32CFNetworkInstallName(dependency.targetInstallName)) {
                        uint64_t providerAddress = 0;
                        bool handled = false;
                        const auto providerStatus = context.translatedBridge != nullptr
                            ? detail::bindWin32CFNetworkProviderSymbol(
                                  imported.name, *context.translatedBridge,
                                  providerAddress, handled)
                            : detail::resolveWin32CFNetworkProviderSymbol(
                                  imported.name, providerAddress, handled);
                        if (!providerStatus) { context.bridgeFailure = providerStatus; return std::nullopt; }
                        if (handled) return providerAddress;
                    }
                    if (context.translatedBridge != nullptr &&
                        (dependency.disposition == DependencyDisposition::CompatibilityLayer ||
                         dependency.disposition == DependencyDisposition::HostForward) &&
                        detail::isWin32SystemConfigurationInstallName(dependency.targetInstallName)) {
                        uint64_t providerAddress = 0;
                        bool handled = false;
                        const auto providerStatus = detail::bindWin32SystemConfigurationProviderSymbol(
                            imported.name, *context.translatedBridge, providerAddress, handled);
                        if (!providerStatus) { context.bridgeFailure = providerStatus; return std::nullopt; }
                        if (handled) return providerAddress;
                    }
                    if ((dependency.disposition == DependencyDisposition::CompatibilityLayer ||
                         dependency.disposition == DependencyDisposition::HostForward) &&
                        detail::isWin32CoreTextInstallName(dependency.targetInstallName)) {
                        uint64_t providerAddress = 0;
                        bool handled = false;
                        const auto providerStatus = context.translatedBridge != nullptr
                            ? detail::bindWin32CoreTextProviderSymbol(
                                  imported.name, *context.translatedBridge,
                                  providerAddress, handled)
                            : detail::resolveWin32CoreTextProviderSymbol(
                                  imported.name, providerAddress, handled);
                        if (!providerStatus) { context.bridgeFailure = providerStatus; return std::nullopt; }
                        if (handled) return providerAddress;
                    }
                    if ((dependency.disposition == DependencyDisposition::CompatibilityLayer ||
                         dependency.disposition == DependencyDisposition::HostForward) &&
                        detail::isWin32QuartzCoreInstallName(dependency.targetInstallName)) {
                        uint64_t providerAddress = 0;
                        bool handled = false;
                        const auto providerStatus = context.translatedBridge != nullptr
                            ? detail::bindWin32QuartzCoreProviderSymbol(
                                  imported.name, *context.translatedBridge,
                                  providerAddress, handled)
                            : detail::resolveWin32QuartzCoreProviderSymbol(
                                  imported.name, providerAddress, handled);
                        if (!providerStatus) { context.bridgeFailure = providerStatus; return std::nullopt; }
                        if (handled) return providerAddress;
                    }
                    if ((dependency.disposition == DependencyDisposition::CompatibilityLayer ||
                         dependency.disposition == DependencyDisposition::HostForward) &&
                        detail::isWin32MetalInstallName(dependency.targetInstallName)) {
                        uint64_t providerAddress = 0;
                        bool handled = false;
                        const auto providerStatus = context.translatedBridge != nullptr
                            ? detail::bindWin32MetalProviderSymbol(
                                  imported.name, *context.translatedBridge,
                                  providerAddress, handled)
                            : detail::resolveWin32MetalProviderSymbol(
                                  imported.name, providerAddress, handled);
                        if (!providerStatus) { context.bridgeFailure = providerStatus; return std::nullopt; }
                        if (handled) return providerAddress;
                    }
                    if (context.translatedBridge != nullptr &&
                        (dependency.disposition == DependencyDisposition::CompatibilityLayer ||
                         dependency.disposition == DependencyDisposition::HostForward) &&
                        detail::isWin32CoreServicesInstallName(dependency.targetInstallName)) {
                        uint64_t providerAddress = 0;
                        bool handled = false;
                        const auto providerStatus = context.translatedBridge != nullptr
                            ? detail::bindWin32CoreServicesProviderSymbol(
                                  imported.name, *context.translatedBridge, providerAddress, handled)
                            : detail::resolveWin32CoreServicesDataSymbol(
                                  imported.name, providerAddress, handled);
                        if (!providerStatus) { context.bridgeFailure = providerStatus; return std::nullopt; }
                        if (handled) return providerAddress;
                    }
                    if (context.translatedBridge != nullptr &&
                        (dependency.disposition == DependencyDisposition::CompatibilityLayer ||
                         dependency.disposition == DependencyDisposition::HostForward) &&
                        detail::isWin32CoreGraphicsInstallName(dependency.targetInstallName)) {
                        uint64_t providerAddress = 0;
                        bool handled = false;
                        const auto providerStatus = detail::bindWin32CoreGraphicsProviderSymbol(
                            imported.name, *context.translatedBridge, providerAddress, handled);
                        if (!providerStatus) { context.bridgeFailure = providerStatus; return std::nullopt; }
                        if (handled) return providerAddress;
                    }
                    if (context.translatedBridge != nullptr &&
                        (dependency.disposition == DependencyDisposition::CompatibilityLayer ||
                         dependency.disposition == DependencyDisposition::HostForward) &&
                        detail::isWin32SecurityInstallName(dependency.targetInstallName)) {
                        uint64_t providerAddress = 0;
                        bool handled = false;
                        const auto providerStatus = detail::bindWin32SecurityProviderSymbol(
                            imported.name, *context.translatedBridge, providerAddress, handled);
                        if (!providerStatus) { context.bridgeFailure = providerStatus; return std::nullopt; }
                        if (handled) return providerAddress;
                    }
                    if (context.translatedBridge != nullptr &&
                        (dependency.disposition == DependencyDisposition::CompatibilityLayer ||
                         dependency.disposition == DependencyDisposition::HostForward) &&
                        detail::isWin32OpenGLInstallName(dependency.targetInstallName)) {
                        uint64_t providerAddress = 0;
                        bool handled = false;
                        auto providerStatus = detail::bindWin32CGLProviderSymbol(
                            imported.name, *context.translatedBridge, providerAddress, handled);
                        if (!providerStatus) { context.bridgeFailure = providerStatus; return std::nullopt; }
                        if (handled) return providerAddress;
                        providerStatus = detail::bindWin32OpenGLProviderSymbol(
                            imported.name, *context.translatedBridge, providerAddress, handled);
                        if (!providerStatus) { context.bridgeFailure = providerStatus; return std::nullopt; }
                        if (handled) return providerAddress;
                    }
                    if (context.translatedBridge != nullptr &&
                        (dependency.disposition == DependencyDisposition::CompatibilityLayer ||
                         dependency.disposition == DependencyDisposition::HostForward) &&
                        detail::isWin32SwiftUICompatInstallName(
                            dependency.targetInstallName)) {
                        uint64_t providerAddress = 0;
                        bool handled = false;
                        const auto providerStatus =
                            detail::bindWin32SwiftUICompatProviderSymbol(
                                imported.name, *context.translatedBridge,
                                providerAddress, handled);
                        if (!providerStatus) {
                            context.bridgeFailure = providerStatus;
                            return std::nullopt;
                        }
                        if (handled) return providerAddress;
                    }
                    if (context.translatedBridge != nullptr &&
                        (dependency.disposition == DependencyDisposition::CompatibilityLayer ||
                         dependency.disposition == DependencyDisposition::HostForward) &&
                        detail::isWin32AppleFrameworkSupportInstallName(
                            dependency.targetInstallName)) {
                        uint64_t providerAddress = 0;
                        bool handled = false;
                        const auto providerStatus =
                            detail::bindWin32AppleFrameworkSupportSymbol(
                                dependency.targetInstallName, imported.name,
                                *context.translatedBridge, providerAddress,
                                handled);
                        if (!providerStatus) {
                            context.bridgeFailure = providerStatus;
                            return std::nullopt;
                        }
                        if (handled) return providerAddress;
                    }
                    if (context.translatedBridge != nullptr &&
                        (dependency.disposition == DependencyDisposition::CompatibilityLayer ||
                         dependency.disposition == DependencyDisposition::HostForward) &&
                        detail::isWin32IOKitInstallName(dependency.targetInstallName)) {
                        uint64_t providerAddress = 0;
                        bool handled = false;
                        const auto providerStatus = detail::bindWin32IOKitProviderSymbol(
                            imported.name, *context.translatedBridge, providerAddress, handled);
                        if (!providerStatus) { context.bridgeFailure = providerStatus; return std::nullopt; }
                        if (handled) return providerAddress;
                    }
                    if (context.translatedBridge != nullptr &&
                        (dependency.disposition == DependencyDisposition::CompatibilityLayer ||
                         dependency.disposition == DependencyDisposition::HostForward) &&
                        detail::isWin32PrintCoreInstallName(dependency.targetInstallName)) {
                        uint64_t providerAddress = 0;
                        bool handled = false;
                        const auto providerStatus = detail::bindWin32PrintCoreProviderSymbol(
                            imported.name, *context.translatedBridge, providerAddress, handled);
                        if (!providerStatus) { context.bridgeFailure = providerStatus; return std::nullopt; }
                        if (handled) return providerAddress;
                    }
                    if (context.translatedBridge != nullptr &&
                        (dependency.disposition == DependencyDisposition::CompatibilityLayer ||
                         dependency.disposition == DependencyDisposition::HostForward) &&
                        detail::isWin32CUPSInstallName(dependency.targetInstallName)) {
                        uint64_t providerAddress = 0;
                        bool handled = false;
                        const auto providerStatus = detail::bindWin32CUPSProviderSymbol(
                            imported.name, *context.translatedBridge, providerAddress, handled);
                        if (!providerStatus) { context.bridgeFailure = providerStatus; return std::nullopt; }
                        if (handled) return providerAddress;
                    }
                    if ((dependency.disposition == DependencyDisposition::CompatibilityLayer ||
                         dependency.disposition == DependencyDisposition::HostForward) &&
                        detail::isWin32UniformTypeIdentifiersInstallName(
                            dependency.targetInstallName)) {
                        uint64_t providerAddress = 0;
                        bool handled = false;
                        const auto providerStatus = context.translatedBridge != nullptr
                            ? detail::bindWin32UniformTypeIdentifiersSymbol(
                                  imported.name, *context.translatedBridge,
                                  providerAddress, handled)
                            : detail::resolveWin32UniformTypeIdentifiersSymbol(
                                  imported.name, providerAddress, handled);
                        if (!providerStatus) {
                            context.bridgeFailure = providerStatus;
                            return std::nullopt;
                        }
                        if (handled) return providerAddress;
                    }
                    if ((dependency.disposition == DependencyDisposition::CompatibilityLayer ||
                         dependency.disposition == DependencyDisposition::HostForward) &&
                        detail::isWin32PackageKitInstallName(
                            dependency.targetInstallName)) {
                        uint64_t providerAddress = 0;
                        bool handled = false;
                        const auto providerStatus = context.translatedBridge != nullptr
                            ? detail::bindWin32PackageKitProviderSymbol(
                                  imported.name, *context.translatedBridge,
                                  providerAddress, handled)
                            : detail::resolveWin32PackageKitProviderSymbol(
                                  imported.name, providerAddress, handled);
                        if (!providerStatus) {
                            context.bridgeFailure = providerStatus;
                            return std::nullopt;
                        }
                        if (handled) return providerAddress;
                    }
                    if ((dependency.disposition == DependencyDisposition::CompatibilityLayer ||
                         dependency.disposition == DependencyDisposition::HostForward) &&
                        detail::isWin32DVTSystemPrerequisitesInstallName(
                            dependency.targetInstallName)) {
                        uint64_t providerAddress = 0;
                        bool handled = false;
                        const auto providerStatus = context.translatedBridge != nullptr
                            ? detail::bindWin32DVTSystemPrerequisitesProviderSymbol(
                                  imported.name, *context.translatedBridge,
                                  providerAddress, handled)
                            : detail::resolveWin32DVTSystemPrerequisitesProviderSymbol(
                                  imported.name, providerAddress, handled);
                        if (!providerStatus) {
                            context.bridgeFailure = providerStatus;
                            return std::nullopt;
                        }
                        if (handled) return providerAddress;
                    }
                    if (context.translatedBridge != nullptr &&
                        dependency.disposition == DependencyDisposition::HostForward &&
                        detail::isWin32LibObjCInstallName(dependency.targetInstallName)) {
                        uint64_t providerAddress = 0;
                        bool handled = false;
                        std::shared_ptr<detail::Win32LibSystemProviderState>
                            libSystemState;
                        if (context.platformSystemProviderState != nullptr) {
                            libSystemState = std::static_pointer_cast<
                                detail::Win32LibSystemProviderState>(
                                    context.platformSystemProviderState);
                        }
                        const auto providerStatus = detail::bindWin32LibObjCProviderCall(
                            imported.name, *context.translatedBridge, appKit_,
                            providerAddress, handled, libSystemState);
                        if (!providerStatus) {
                            context.bridgeFailure = providerStatus;
                            return std::nullopt;
                        }
                        if (handled) return providerAddress;
                    }
                    if (context.translatedBridge != nullptr &&
                        context.platformSystemProviderState != nullptr &&
                        (dependency.disposition == DependencyDisposition::CompatibilityLayer ||
                         dependency.disposition == DependencyDisposition::HostForward) &&
                        detail::isWin32LibSystemInstallName(dependency.targetInstallName)) {
                        auto providerState = std::static_pointer_cast<
                            detail::Win32LibSystemProviderState>(
                                context.platformSystemProviderState);
                        uint64_t providerAddress = 0;
                        bool handled = false;
                        const auto providerStatus = detail::bindWin32LibSystemProviderSymbol(
                            imported.name, *context.translatedBridge, providerState,
                            providerAddress, handled);
                        if (!providerStatus) {
                            context.bridgeFailure = providerStatus;
                            return std::nullopt;
                        }
                        if (handled) return providerAddress;
                        if (imported.lazyBind) {
                            const auto lazyStatus = detail::bindWin32LibSystemLazyTrap(
                                imported.name, *context.translatedBridge, providerAddress);
                            if (!lazyStatus) { context.bridgeFailure = lazyStatus; return std::nullopt; }
                            return providerAddress;
                        }
                    }
                    if (context.translatedBridge != nullptr &&
                        context.platformSystemProviderState != nullptr &&
                        (dependency.disposition == DependencyDisposition::CompatibilityLayer ||
                         dependency.disposition == DependencyDisposition::HostForward) &&
                        detail::isWin32LibCxxInstallName(dependency.targetInstallName)) {
                        auto providerState = std::static_pointer_cast<
                            detail::Win32LibSystemProviderState>(
                                context.platformSystemProviderState);
                        uint64_t providerAddress = 0;
                        bool handled = false;
                        const auto providerStatus = detail::bindWin32LibCxxProviderSymbol(
                            imported.name, *context.translatedBridge, providerState,
                            providerAddress, handled);
                        if (!providerStatus) {
                            context.bridgeFailure = providerStatus;
                            return std::nullopt;
                        }
                        if (handled) return providerAddress;
                    }
#endif
                    if (context.translatedBridge != nullptr &&
                        (dependency.disposition == DependencyDisposition::CompatibilityLayer ||
                         dependency.disposition == DependencyDisposition::HostForward)) {
                        // NativeAugmented providers expose the guest libraries
                        // the Apple framework re-exported. Typed providers own
                        // the symbols they implement; the real overlay image
                        // fills the rest (for example Foundation's Swift
                        // overlay), exactly as the signed facade would.
                        for (const auto& reexportedPath :
                             dependency.reexportedImagePaths) {
                            const auto image =
                                context.guestExports.find(reexportedPath);
                            if (image == context.guestExports.end()) continue;
                            const auto symbol = image->second.find(imported.name);
                            if (symbol != image->second.end()) {
                                return symbol->second;
                            }
                        }
                        if (!imported.weakImport) {
                            context.bridgeFailure = core::Status::error(
                                core::StatusCode::Unsupported,
                                "ARM64 DBT host/compatibility import requires a typed bridge: " +
                                    imported.name + " (imported by " + image + ")");
                        }
                        return std::nullopt;
                    }
                    if (dependency.disposition ==
                        DependencyDisposition::CompatibilityLayer) {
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
                    auto library = context.libraries.find(dependency.targetInstallName);
                    if (library == context.libraries.end()) {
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
                        library = context.libraries
                                      .emplace(dependency.targetInstallName,
                                               std::move(retained))
                                      .first;
                    }
                    handle = library->second.get();
                } else {
                    for (const auto& [path, exports] : context.guestExports) {
                        (void)path;
                        if (const auto symbol = exports.find(imported.name);
                            symbol != exports.end()) {
                            return symbol->second;
                        }
                    }
                    // Import ordinals of -3 (flat namespace) carry no library
                    // identity. The Swift runtime imports its Itanium
                    // allocation functions that way, so route the libc++
                    // surface by symbol before reporting a missing bridge.
#if defined(_WIN32)
                    if (context.translatedBridge != nullptr &&
                        context.platformSystemProviderState != nullptr) {
                        auto providerState = std::static_pointer_cast<
                            detail::Win32LibSystemProviderState>(
                                context.platformSystemProviderState);
                        uint64_t providerAddress = 0;
                        bool handled = false;
                        const auto providerStatus = detail::bindWin32LibCxxProviderSymbol(
                            imported.name, *context.translatedBridge, providerState,
                            providerAddress, handled);
                        if (!providerStatus) {
                            context.bridgeFailure = providerStatus;
                            return std::nullopt;
                        }
                        if (handled) return providerAddress;
                    }
#endif
                    if (context.translatedBridge != nullptr) {
                        if (!imported.weakImport) {
                            context.bridgeFailure = core::Status::error(
                                core::StatusCode::Unsupported,
                                "ARM64 DBT flat host import requires a typed bridge: " +
                                    imported.name + " (imported by " + image + ")");
                        }
                        return std::nullopt;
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
}

core::Status ApplicationRuntime::applyImageFixups(
    const std::string& path, loader::MappedImage& image,
    const loader::SymbolResolver& resolver,
    loader::ChainedFixupsInfo& fixups,
    const loader::SharedCacheGuestImageResolver& sharedCacheGuestResolver) const {
    const bool sharedCache = image.info().sharedCacheExtracted;
    const bool sharedCacheAudit = sharedCache && importAuditPath().has_value();
    const bool chained = image.info().chainedFixups.has_value();
    const std::string_view encodingName =
        sharedCache ? (sharedCacheAudit ? "shared-cache-imports"
                                        : "shared-cache-relocation")
                    : (chained ? "chained" : "legacy-dyld");
    emitInitializationTrace("fixup-enter", path, encodingName);
    // Without hardware PAC, translated ARM64e guests run with unsigned
    // pointers: authenticated fixups store the raw target, and the
    // translator treats signing/authentication as the identity.
    loader::AuthenticatedPointerSigner signer;
    if constexpr (exec::usesUnsignedPointerAuthentication()) {
        signer = [](uint64_t targetAddress, const loader::FixupRecord&) {
            return std::optional<uint64_t>{targetAddress};
        };
    }
    const auto status =
        sharedCache
            ? (sharedCacheAudit
                   ? sharedCacheImports_.apply(path, image, resolver, fixups)
                   : sharedCacheRelocation_.apply(path, image, resolver, fixups,
                                                  signer, sharedCacheGuestResolver))
            : (chained ? chainedFixups_.apply(path, image, resolver, fixups, signer)
                       : legacyDyldFixups_.apply(path, image, resolver, fixups));
    if (status) {
        emitInitializationTrace("fixup-complete", path, encodingName, {},
                                fixups.fixups.size());
    }
    return status;
}

core::Status ApplicationRuntime::prepareAtAddresses(
    const std::string& bundlePath, uint64_t loadAddress,
    const std::unordered_map<std::string, uint64_t>& guestLoadAddresses,
    PreparedApplication& out, bool allowUnverifiedSignatures,
    exec::AArch64HostCallBridge* translatedBridge,
    std::shared_ptr<void> platformSystemProviderState) const {
    PreparedApplication prepared;
    auto status = preflightImpl(bundlePath, prepared.plan, allowUnverifiedSignatures);
    if (!status) {
        return status;
    }
    if (!prepared.plan.mainImage.chainedFixups.has_value() &&
        !prepared.plan.mainImage.dyldInfo.has_value() &&
        !prepared.plan.mainImage.sharedCacheExtracted) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Mach-O executable has no supported relocation metadata");
    }
    const auto* mainExpectedDigest = prepared.plan.mainImage.verifiedSourceDigest.has_value()
        ? &*prepared.plan.mainImage.verifiedSourceDigest : nullptr;
    status = loader_.materializeImage(
        prepared.plan.application.executablePath, loadAddress, prepared.image,
        protectedImageMaterializer_.get(), mainExpectedDigest);
    if (!status) {
        return status;
    }
    emitInitializationTrace("image-load", "@main");
    prepared.guestImages.reserve(prepared.plan.guestImages.size());
    for (const auto& guestPlan : prepared.plan.guestImages) {
        if (!guestPlan.image.chainedFixups.has_value() &&
            !guestPlan.image.dyldInfo.has_value() &&
            !guestPlan.image.sharedCacheExtracted) {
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
        const auto* guestExpectedDigest = guestPlan.image.verifiedSourceDigest.has_value()
            ? &*guestPlan.image.verifiedSourceDigest : nullptr;
        status = loader_.materializeImage(
            guestPlan.path, guestLoadAddress, guest.image,
            protectedImageMaterializer_.get(), guestExpectedDigest);
        if (!status) {
            return status;
        }
        emitInitializationTrace("image-load", guestPlan.path);
        prepared.guestImages.push_back(std::move(guest));
    }

    const compatibility::ShimDescriptor* appKitDescriptor = nullptr;
#if defined(_WIN32)
    appKitDescriptor = shimRegistry_.resolve("AppKit");
#endif
    const auto usesAppKitProvider = [appKitDescriptor](const auto& dependency) {
        if (dependency.disposition != DependencyDisposition::CompatibilityLayer) return false;
        if (dependency.targetInstallName == "@mosaic/AppKit") return true;
        return appKitDescriptor != nullptr &&
               dependency.targetInstallName == appKitDescriptor->runtimeInstallName;
    };
    const bool usesAppKitCompatibility =
        std::any_of(prepared.plan.dependencies.begin(), prepared.plan.dependencies.end(),
                    usesAppKitProvider) ||
        std::any_of(prepared.plan.guestImages.begin(), prepared.plan.guestImages.end(),
                    [&](const auto& guest) {
                        return std::any_of(guest.dependencies.begin(), guest.dependencies.end(),
                                           usesAppKitProvider);
                    });
    if (usesAppKitCompatibility) {
        status = appKit_.initializeRuntime();
        if (!status) {
            return status;
        }
    }

    SymbolResolverContext linkContext;
    linkContext.translatedBridge = translatedBridge;
    linkContext.platformSystemProviderState = std::move(platformSystemProviderState);
    status = populateGuestExports(prepared.guestImages, linkContext);
    if (!status) return status;

    const loader::SharedCacheGuestImageResolver sharedCacheGuestResolver =
        [&prepared](std::string_view library,
                    uint64_t preferredAddress) -> std::optional<uint64_t> {
        const auto lookup = [&](const loader::MappedImage& image,
                                const loader::ImageInfo& imageInfo)
            -> std::optional<uint64_t> {
            if (!imageInfo.sharedCacheExtracted ||
                imageInfo.installName != library) {
                return std::nullopt;
            }
            if (preferredAddress < image.preferredBaseAddress() ||
                !image.offsetForVMAddress(preferredAddress, 1U).has_value()) {
                return std::nullopt;
            }
            return image.runtimeAddressForVMAddress(preferredAddress);
        };
        for (const auto& guest : prepared.guestImages) {
            if (const auto address = lookup(guest.image, guest.plan.image)) {
                return address;
            }
        }
        return lookup(prepared.image, prepared.plan.mainImage);
    };

    size_t auditFixupFailures = 0;
    for (auto& guest : prepared.guestImages) {
        const auto resolver = auditingResolver(
            guest.plan.path, guest.plan.dependencies,
            makeSymbolResolver(guest.plan.path, guest.plan.dependencies, linkContext),
            linkContext.bridgeFailure);
        status = applyImageFixups(guest.plan.path, guest.image, resolver, guest.fixups,
                                  sharedCacheGuestResolver);
        if (!status) {
            // In audit mode one image's fixup problem must not end the survey:
            // the remaining roots are still worth inspecting, and the failure
            // itself is reported below. An executing guest keeps the strict
            // behaviour because a half-relocated image is unusable.
            if (importAuditPath().has_value() &&
                !linkContext.bridgeFailure.has_value()) {
                std::fprintf(stderr, "[mosaic:audit] fixup failure in %s: %s\n",
                             guest.plan.path.c_str(), status.message.c_str());
                ++auditFixupFailures;
                continue;
            }
            if (linkContext.bridgeFailure.has_value()) return *linkContext.bridgeFailure;
            return status;
        }
        if (guest.plan.image.sharedCacheExtracted && !guest.fixups.applied) {
            // Import-audit mode decodes only the image's provable import table;
            // TLS/ObjC metadata reads slide pointers and would need relocation.
            emitInitializationTrace("shared-cache-import-audit", guest.plan.path);
            continue;
        }
        emitInitializationTrace("tls-prepare-enter", guest.plan.path);
        bool threadLocalsPrepared = false;
        status = detail::prepareThreadLocalVariables(
            guest.image, prepared.retainedRuntimeObjects, threadLocalsPrepared);
        if (!status) {
            return status;
        }
        prepared.threadLocalImageCount += threadLocalsPrepared ? 1 : 0;
        emitInitializationTrace("tls-prepare-complete", guest.plan.path, {}, {},
                                threadLocalsPrepared ? 1 : 0);
        emitInitializationTrace("objc-prepare-enter", guest.plan.path);
        status = objc::prepareImage(guest.image, guest.objectiveC);
        if (!status) {
            return status;
        }
        emitInitializationTrace("objc-prepare-complete", guest.plan.path, {}, {},
                                guest.objectiveC.selectorsRegistered);
    }
    if (auditFixupFailures != 0) {
        std::fprintf(stderr,
                     "[mosaic:audit] %zu guest images could not apply chained "
                     "fixups; their remaining imports were not audited\n",
                     auditFixupFailures);
    }
    const auto mainResolver = auditingResolver(
        prepared.plan.application.executablePath, prepared.plan.dependencies,
        makeSymbolResolver(prepared.plan.application.executablePath,
                           prepared.plan.dependencies, linkContext),
        linkContext.bridgeFailure);
    status = applyImageFixups(prepared.plan.application.executablePath, prepared.image,
                              mainResolver, prepared.fixups, sharedCacheGuestResolver);
    if (!status) {
        if (importAuditPath().has_value()) {
            std::fprintf(stderr,
                         "[mosaic:audit] fixup failure in main executable %s: %s\n",
                         prepared.plan.application.executablePath.c_str(),
                         status.message.c_str());
        }
        if (linkContext.bridgeFailure.has_value()) return *linkContext.bridgeFailure;
        return status;
    }
    if (prepared.image.info().sharedCacheExtracted && !prepared.fixups.applied) {
        emitInitializationTrace("shared-cache-import-audit", "@main");
    } else {
        emitInitializationTrace("tls-prepare-enter", "@main");
        bool mainThreadLocalsPrepared = false;
        status = detail::prepareThreadLocalVariables(
            prepared.image, prepared.retainedRuntimeObjects, mainThreadLocalsPrepared);
        if (!status) {
            return status;
        }
        prepared.threadLocalImageCount += mainThreadLocalsPrepared ? 1 : 0;
        emitInitializationTrace("tls-prepare-complete", "@main", {}, {},
                                mainThreadLocalsPrepared ? 1 : 0);
        emitInitializationTrace("objc-prepare-enter", "@main");
        status = objc::prepareImage(prepared.image, prepared.objectiveC);
        if (!status) {
            return status;
        }
        emitInitializationTrace("objc-prepare-complete", "@main", {}, {},
                                prepared.objectiveC.selectorsRegistered);
    }
    for (auto& [installName, library] : linkContext.libraries) {
        (void)installName;
        prepared.retainedRuntimeObjects.push_back(std::move(library));
    }
    if (importAuditPath().has_value()) {
        // An audit deliberately binds unresolved imports to a sentinel and
        // skips execution mappings, so execution readiness says nothing about
        // survey coverage. Reaching this point means every planned image was
        // walked; executeMainImpl stops right after this returns.
        emitInitializationTrace("preparation-audit-complete", "@main");
        out = std::move(prepared);
        return core::Status::ok();
    }
    if (!prepared.isReadyForExecution()) {
        emitInitializationTrace("preparation-blocked", "@main");
        return core::Status::error(core::StatusCode::Unsupported,
                                   "application preparation did not reach executable state");
    }
    emitInitializationTrace("preparation-ready", "@main");
    out = std::move(prepared);
    return core::Status::ok();
}


}  // namespace mosaic::runtime
