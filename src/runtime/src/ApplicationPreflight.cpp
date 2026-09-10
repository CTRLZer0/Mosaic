// Mosaic — application preflight and private dependency closure planning.
// SPDX-License-Identifier: AGPL-3.0-only
#include <mosaic/runtime/FrameworkRouteResolver.h>
#include <mosaic/runtime/ApplicationRuntime.h>

#include <algorithm>
#include <filesystem>
#include <functional>
#include <set>
#include <system_error>

#include "ApplicationRuntimeTrace.h"

namespace mosaic::runtime {
namespace {

using detail::emitInitializationTrace;

bool pathIsWithin(const std::filesystem::path& parent,
                  const std::filesystem::path& child) {
    const auto [parentEnd, childEnd] =
        std::mismatch(parent.begin(), parent.end(), child.begin(), child.end());
    (void)childEnd;
    return parentEnd == parent.end();
}

core::Status validateRuntimeArchitecture(const loader::ImageInfo& image) {
#if !defined(__APPLE__)
    if (image.architecture == loader::Architecture::Arm64e) {
        return core::Status::error(
            core::StatusCode::Unsupported,
            "ARM64e guest execution requires pointer-authentication support in the selected provider");
    }
    if (image.architecture == loader::Architecture::X86_64) {
        return core::Status::error(
            core::StatusCode::Unsupported,
            "x86_64 guest execution requires an x86_64 execution provider");
    }
#endif
    return core::Status::ok();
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


}  // namespace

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
    status = validateRuntimeArchitecture(plan.mainImage);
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
#if !defined(__APPLE__)
        plan.codeSignatureValid = true;
#endif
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
#if defined(_WIN32)
            const auto resolvedRoute =
                resolveFrameworkRoute(router_, shimRegistry_, installName);
#else
            std::optional<routing::Route> resolvedRoute;
            if (const auto route = router_.resolve(installName)) resolvedRoute = *route;
#endif
            if (resolvedRoute) {
                dependency.targetInstallName = resolvedRoute->targetInstallName;
                dependency.disposition = resolvedRoute->forwardsToHost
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
        guestStatus = validateRuntimeArchitecture(guest.image);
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


}  // namespace mosaic::runtime
