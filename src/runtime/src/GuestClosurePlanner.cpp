// Mosaic — reusable private guest dependency-closure planner.
// SPDX-License-Identifier: AGPL-3.0-only
#include "GuestClosurePlanner.h"

#include "SignaturePolicy.h"

#include <mosaic/exec/PointerAuthentication.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <system_error>
#include <utility>

#include "ApplicationRuntimeTrace.h"

namespace mosaic::runtime::detail {
namespace {

bool pathIsWithin(const std::filesystem::path& parent,
                  const std::filesystem::path& child) {
    const auto [parentEnd, childEnd] =
        std::mismatch(parent.begin(), parent.end(), child.begin(), child.end());
    (void)childEnd;
    return parentEnd == parent.end();
}

}  // namespace

core::Status validateRuntimeArchitecture(const loader::ImageInfo& image) {
    (void)image;
#if !defined(__APPLE__)
    // Translated execution runs ARM64e with unsigned pointers (see
    // mosaic/exec/PointerAuthentication.h); other non-Apple builds have no
    // way to honour pointer authentication.
    if (image.architecture == loader::Architecture::Arm64e &&
        !exec::usesUnsignedPointerAuthentication()) {
        return core::Status::error(core::StatusCode::Unsupported,
            "ARM64e guest execution requires pointer-authentication support in the selected provider");
    }
    if (image.architecture == loader::Architecture::X86_64) {
        return core::Status::error(core::StatusCode::Unsupported,
            "x86_64 guest execution requires an x86_64 execution provider");
    }
#endif
    return core::Status::ok();
}

GuestClosurePlanner::GuestClosurePlanner(
    const process::ApplicationInfo& application,
    const loader::MachOLoader& loader,
    const loader::CodeSignatureVerifier& verifier,
    FrameworkRouteLookup routeLookup,
    bool allowUnverifiedSignatures,
    std::string systemRuntimeRoot,
    const loader::ProtectedImageMaterializer* protectedImageMaterializer,
    const compatibility::ShimRegistry* shimRegistry)
    : application_(application),
      loader_(loader),
      verifier_(verifier),
      routeLookup_(std::move(routeLookup)),
      allowUnverifiedSignatures_(allowUnverifiedSignatures),
      systemRuntimeRoot_(std::move(systemRuntimeRoot)),
      protectedImageMaterializer_(protectedImageMaterializer),
      shimRegistry_(shimRegistry) {
    if (systemRuntimeRoot_.empty()) {
        if (const char* root = std::getenv("MOSAIC_DARWIN_RUNTIME_ROOT");
            root != nullptr && root[0] != '\0') {
            systemRuntimeRoot_ = root;
        }
    }
}

std::optional<std::string> GuestClosurePlanner::resolveSystemRuntimePath(
    std::string_view installName) const {
    if (systemRuntimeRoot_.empty() || installName.empty()) return std::nullopt;

    // Toolchain copies of Darwin system overlays carry an @rpath install name
    // (e.g. "@rpath/libswiftDispatch.dylib") because they are meant to be
    // embedded in an application bundle. A Darwin system runtime root is the
    // bundle replacement for those libraries, so resolve them from the same
    // locations dyld would search for a system runtime.
    constexpr std::string_view kRPath = "@rpath/";
    std::vector<std::filesystem::path> relativeCandidates;
    if (installName.starts_with(kRPath)) {
        const std::filesystem::path name(installName.substr(kRPath.size()));
        if (name.empty() || name.is_absolute()) return std::nullopt;
        relativeCandidates.emplace_back(std::filesystem::path("usr/lib/swift") / name);
        relativeCandidates.emplace_back(std::filesystem::path("usr/lib") / name);
    } else {
        while (!installName.empty() && installName.front() == '/')
            installName.remove_prefix(1);
        if (installName.empty()) return std::nullopt;
        relativeCandidates.emplace_back(std::filesystem::path(installName));
    }

    std::error_code error;
    const auto root = std::filesystem::weakly_canonical(systemRuntimeRoot_, error);
    if (error || !std::filesystem::is_directory(root, error) || error)
        return std::nullopt;
    for (const auto& relative : relativeCandidates) {
        const auto candidate =
            std::filesystem::weakly_canonical(root / relative, error);
        if (!error && pathIsWithin(root, candidate) &&
            std::filesystem::is_regular_file(candidate, error) && !error)
            return candidate.string();
        error.clear();
    }
    return std::nullopt;
}

std::optional<std::string> GuestClosurePlanner::resolvePath(
    const std::string& requesterPath,
    const RunPathStack& runPathStack,
    std::string_view installName) const {
    const std::filesystem::path bundle(application_.bundlePath);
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
                        std::filesystem::path(application_.executablePath).parent_path() /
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
        candidates.push_back(std::filesystem::path(application_.executablePath).parent_path() /
                             installName.substr(kExecutablePath.size()));
    } else if (std::filesystem::path(installName).is_absolute()) {
        candidates.emplace_back(installName);
    } else {
        return std::nullopt;
    }
    std::error_code error;
    const auto canonicalBundle = std::filesystem::weakly_canonical(bundle, error);
    if (error) return std::nullopt;

    for (auto candidate : candidates) {
        error.clear();
        if (!std::filesystem::is_regular_file(candidate, error) || error) {
            error.clear();
            // Some extracted bundle symlinks use POSIX separators in their
            // reparse target, which Win32 path APIs reject until the target is
            // resolved explicitly.
            const auto linkStatus =
                std::filesystem::symlink_status(candidate, error);
            if (error || linkStatus.type() != std::filesystem::file_type::symlink) {
                error.clear();
                continue;
            }
            const auto target = std::filesystem::read_symlink(candidate, error);
            if (error || target.empty()) {
                error.clear();
                continue;
            }
            auto resolved = target.is_absolute()
                                ? target
                                : candidate.parent_path() / target;
            resolved = resolved.lexically_normal();
            error.clear();
            if (!std::filesystem::is_regular_file(resolved, error) || error) {
                error.clear();
                continue;
            }
            candidate = std::move(resolved);
        }
        const auto canonical = std::filesystem::weakly_canonical(candidate, error);
        if (!error && pathIsWithin(canonicalBundle, canonical)) {
            return canonical.string();
        }
        error.clear();
    }
    return std::nullopt;
}

core::Status GuestClosurePlanner::classifyDependencies(
    const std::string& requesterPath,
    const loader::ImageInfo& requester,
    std::vector<DependencyPlan>& dependencies) {
    return classifyDependenciesImpl(requesterPath, requester, dependencies, {});
}

core::Status GuestClosurePlanner::classifyDependenciesImpl(
    const std::string& requesterPath,
    const loader::ImageInfo& requester,
    std::vector<DependencyPlan>& dependencies,
    const RunPathStack& inheritedRunPaths) {
    RunPathStack activeRunPaths = inheritedRunPaths;
    activeRunPaths.insert(activeRunPaths.begin(),
                          {requesterPath, requester.runPaths});

    for (size_t dependencyIndex = 0;
         dependencyIndex < requester.dependencies.size(); ++dependencyIndex) {
        const auto& installName = requester.dependencies[dependencyIndex];
        DependencyPlan dependency;
        dependency.installName = installName;

        const bool upward =
            std::find(requester.upwardDependencyIndexes.begin(),
                      requester.upwardDependencyIndexes.end(),
                      dependencyIndex) != requester.upwardDependencyIndexes.end();
        if (const auto systemGuestPath = resolveSystemRuntimePath(installName)) {
            dependency.targetInstallName = *systemGuestPath;
            dependency.disposition = DependencyDisposition::GuestImage;
            // LC_LOAD_UPWARD_DYLIB names a library that links the requester
            // (for example CoreFoundation's upward edge to Foundation when
            // Foundation re-exports CoreFoundation). dyld resolves symbols
            // through an already-loaded image rather than recursively loading
            // it, so never recurse into upward edges: following one would
            // always revisit the requester's loader closure.
            dependency.targetInstallName = *systemGuestPath;
            dependency.disposition = DependencyDisposition::GuestImage;
            if (!upward) {
                auto status = inspectGuestImage(*systemGuestPath, activeRunPaths);
                if (!status) return status;
            }
        } else if (const auto route = routeLookup_(installName)) {
            dependency.targetInstallName = route->targetInstallName;
            dependency.disposition = route->forwardsToHost
                ? DependencyDisposition::HostForward
                : DependencyDisposition::CompatibilityLayer;
            if (dependency.disposition == DependencyDisposition::CompatibilityLayer) {
                auto status = planProviderReexports(installName, dependency,
                                                    activeRunPaths);
                if (!status) return status;
            }
        } else if (const auto guestPath =
                       resolvePath(requesterPath, activeRunPaths, installName)) {
            dependency.targetInstallName = *guestPath;
            dependency.disposition = DependencyDisposition::GuestImage;
            if (!upward) {
                auto status = inspectGuestImage(*guestPath, activeRunPaths);
                if (!status) return status;
            }
        } else if (std::find(requester.weakDependencyIndexes.begin(),
                             requester.weakDependencyIndexes.end(),
                             dependencyIndex) != requester.weakDependencyIndexes.end()) {
            dependency.disposition = DependencyDisposition::WeakMissing;
        }
        dependencies.push_back(std::move(dependency));
    }
    return core::Status::ok();
}

core::Status GuestClosurePlanner::planProviderReexports(
    std::string_view installName, DependencyPlan& dependency,
    const RunPathStack& runPaths) {
    if (shimRegistry_ == nullptr) return core::Status::ok();
    const auto* descriptor = shimRegistry_->resolveInstallName(installName);
    if (descriptor == nullptr || descriptor->reexportedLibraries.empty()) {
        return core::Status::ok();
    }
    for (const auto& library : descriptor->reexportedLibraries) {
        const auto path = resolveSystemRuntimePath(library);
        if (!path.has_value()) {
            // The audit must still see the gap: imports stay unresolved and
            // appear in the provider's row instead of failing preparation.
            emitInitializationTrace("provider-reexport-missing", library,
                                    dependency.targetInstallName);
            continue;
        }
        if (std::find(dependency.reexportedImagePaths.begin(),
                      dependency.reexportedImagePaths.end(), *path) !=
            dependency.reexportedImagePaths.end()) {
            continue;
        }
        dependency.reexportedImagePaths.push_back(*path);
        emitInitializationTrace("provider-reexport", *path,
                                dependency.targetInstallName);
        // A re-exported overlay still imports from the framework that
        // re-exports it (libswiftFoundation imports Foundation). dyld treats
        // that edge as already satisfied; recursing here would report a false
        // dependency cycle.
        if (visiting_.contains(*path) || completed_.contains(*path)) continue;
        auto status = inspectGuestImage(*path, runPaths);
        if (!status) return status;
    }
    return core::Status::ok();
}

core::Status GuestClosurePlanner::inspectGuestImage(
    const std::string& path,
    const RunPathStack& inheritedRunPaths,
    bool allowExecutableRoot) {
    if (completed_.contains(path)) return core::Status::ok();
    if (!visiting_.insert(path).second) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "cyclic guest dylib dependencies are not supported: " + path);
    }
    // Audit-all continues after a root fails, so a failed inspection must not
    // leave its path in visiting_ and make later roots look cyclic.
    struct VisitingGuard {
        std::set<std::string>& visiting;
        const std::string& path;
        bool committed = false;
        ~VisitingGuard() {
            if (!committed) visiting.erase(path);
        }
    } visitingGuard{visiting_, path};

    GuestImagePlan guest;
    guest.path = path;
    auto status = loader_.inspectImage(path, guest.image);
    if (!status) return status;
    status = validateRuntimeArchitecture(guest.image);
    if (!status) return core::Status::error(status.code, status.message + ": " + path);
    if (guest.image.type != loader::ImageType::DynamicLibrary &&
        !(allowExecutableRoot &&
          (guest.image.type == loader::ImageType::Executable ||
           guest.image.type == loader::ImageType::Bundle))) {
        return core::Status::error(core::StatusCode::InvalidFormat,
            allowExecutableRoot
                ? "dynamic exec root is not a Mach-O executable, bundle or dylib"
                : "private bundle dependency is not a Mach-O dylib");
    }

    loader::CodeSignatureInfo signature;
    status = verifier_.verify(path, guest.image, signature);
    if (!status) {
        const bool probeSafeFailure = detail::mayBypassUnverifiedSignatureFailure(
            allowUnverifiedSignatures_, status.code);
        if (!probeSafeFailure) return status;
        emitInitializationTrace("signature-probe-bypass", path);
        guest.codeSignatureAccepted = true;
    } else {
        guest.codeSignatureValid = signature.codeSlotsValid;
        guest.codeSignatureAccepted = signature.codeSlotsValid;
        guest.image.verifiedSourceDigest = signature.sourceDigest;
    }
    loader::MappedImage mapping;
    const auto* expectedDigest = guest.image.verifiedSourceDigest.has_value()
        ? &*guest.image.verifiedSourceDigest : nullptr;
    status = loader_.materializeImage(
        path, 0, mapping, protectedImageMaterializer_, expectedDigest);
    if (!status) return status;
    guest.mappedImageSize = mapping.virtualSpanSize();

    status = classifyDependenciesImpl(path, guest.image, guest.dependencies,
                                      inheritedRunPaths);
    if (!status) return status;

    visiting_.erase(path);
    completed_.insert(path);
    visitingGuard.committed = true;
    images_.push_back(std::move(guest));
    return core::Status::ok();
}

core::Status GuestClosurePlanner::planDynamic(
    const std::string& requesterPath,
    const loader::ImageInfo& requester,
    std::string_view requestedInstallName,
    std::vector<GuestImagePlan>& out) {
    RunPathStack activeRunPaths{{requesterPath, requester.runPaths}};
    auto path = resolveSystemRuntimePath(requestedInstallName);
    if (!path.has_value()) {
        path = resolvePath(requesterPath, activeRunPaths, requestedInstallName);
    }
    if (!path.has_value()) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "dynamic guest image could not be resolved inside the application bundle");
    }
    auto status = inspectGuestImage(*path, activeRunPaths);
    if (!status) return status;
    out = images_;
    return core::Status::ok();
}


core::Status GuestClosurePlanner::planDynamicExecutable(
    const std::string& requesterPath, const loader::ImageInfo& requester,
    std::string_view requestedPath, std::vector<GuestImagePlan>& out) {
    RunPathStack activeRunPaths{{requesterPath, requester.runPaths}};
    auto path = resolvePath(requesterPath, activeRunPaths, requestedPath);
    if (!path.has_value()) {
        return core::Status::error(core::StatusCode::NotFound,
            "dynamic guest executable could not be resolved inside the application bundle");
    }
    auto status = inspectGuestImage(*path, activeRunPaths, true);
    if (!status) return status;
    out = images_;
    if (out.empty() || out.back().image.type != loader::ImageType::Executable) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "dynamic exec closure has no executable root");
    }
    return core::Status::ok();
}

std::vector<GuestImagePlan> GuestClosurePlanner::takeImages() {
    return std::move(images_);
}

core::Status GuestClosurePlanner::planRootImage(const std::string& path,
                                                bool allowExecutableRoot) {
    std::error_code error;
    const auto canonical = std::filesystem::weakly_canonical(path, error);
    const std::string root = error ? path : canonical.string();
    return inspectGuestImage(root, {}, allowExecutableRoot);
}

}  // namespace mosaic::runtime::detail
