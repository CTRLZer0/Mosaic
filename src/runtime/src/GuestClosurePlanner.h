// Mosaic - reusable private guest dependency-closure planner.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/routing/FrameworkRouter.h>
#include <mosaic/runtime/ApplicationRuntime.h>

namespace mosaic::runtime::detail {

core::Status validateRuntimeArchitecture(const loader::ImageInfo& image);

using FrameworkRouteLookup =
    std::function<std::optional<routing::Route>(std::string_view installName)>;

class GuestClosurePlanner {
public:
    GuestClosurePlanner(const process::ApplicationInfo& application,
                        const loader::MachOLoader& loader,
                        const loader::CodeSignatureVerifier& verifier,
                        FrameworkRouteLookup routeLookup,
                        bool allowUnverifiedSignatures,
                        std::string systemRuntimeRoot = {},
                        const loader::ProtectedImageMaterializer* protectedImageMaterializer = nullptr,
                        const compatibility::ShimRegistry* shimRegistry = nullptr);

    core::Status classifyDependencies(
        const std::string& requesterPath, const loader::ImageInfo& requester,
        std::vector<DependencyPlan>& dependencies);
    core::Status planDynamic(
        const std::string& requesterPath, const loader::ImageInfo& requester,
        std::string_view requestedInstallName,
        std::vector<GuestImagePlan>& out);
    core::Status planDynamicExecutable(
        const std::string& requesterPath, const loader::ImageInfo& requester,
        std::string_view requestedPath, std::vector<GuestImagePlan>& out);

    /// Plans one image as an additional closure root (Phase F audit). The path
    /// is canonicalized so repeated roots and already-planned dependencies are
    /// deduplicated by the same key the dependency resolver uses.
    core::Status planRootImage(const std::string& path,
                               bool allowExecutableRoot = false);

    std::vector<GuestImagePlan> takeImages();

private:
    struct RunPathImage {
        std::string path;
        std::vector<std::string> runPaths;
    };
    using RunPathStack = std::vector<RunPathImage>;

    core::Status classifyDependenciesImpl(
        const std::string& requesterPath, const loader::ImageInfo& requester,
        std::vector<DependencyPlan>& dependencies,
        const RunPathStack& inheritedRunPaths);
    core::Status inspectGuestImage(
        const std::string& path, const RunPathStack& inheritedRunPaths,
        bool allowExecutableRoot = false);
    /// Plans every guest library a compatibility provider declares as its
    /// re-export, so imports bound to the provider can be satisfied by the
    /// real guest image when the typed provider has no implementation.
    core::Status planProviderReexports(
        std::string_view installName, DependencyPlan& dependency,
        const RunPathStack& runPaths);
    std::optional<std::string> resolveSystemRuntimePath(
        std::string_view installName) const;
    std::optional<std::string> resolvePath(
        const std::string& requesterPath, const RunPathStack& runPathStack,
        std::string_view installName) const;

    const process::ApplicationInfo& application_;
    const loader::MachOLoader& loader_;
    const loader::CodeSignatureVerifier& verifier_;
    FrameworkRouteLookup routeLookup_;
    bool allowUnverifiedSignatures_ = false;
    std::string systemRuntimeRoot_;
    const loader::ProtectedImageMaterializer* protectedImageMaterializer_ = nullptr;
    const compatibility::ShimRegistry* shimRegistry_ = nullptr;
    std::set<std::string> visiting_;
    std::set<std::string> completed_;
    std::vector<GuestImagePlan> images_;
};

}  // namespace mosaic::runtime::detail
