#pragma once

#include <string>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/loader/MachOLoader.h>
#include <mosaic/process/ApplicationBundle.h>
#include <mosaic/routing/FrameworkRouter.h>

namespace mosaic::runtime {

enum class DependencyDisposition {
    HostForward,
    CompatibilityLayer,
    Unresolved,
};

struct DependencyPlan {
    std::string installName;
    std::string targetInstallName;
    DependencyDisposition disposition = DependencyDisposition::Unresolved;
};

struct LaunchPlan {
    process::ApplicationInfo application;
    loader::ImageInfo mainImage;
    std::vector<DependencyPlan> dependencies;

    bool isReady() const;
};

class ApplicationRuntime {
public:
    ApplicationRuntime();

    core::Status preflight(const std::string& bundlePath, LaunchPlan& out) const;
    void addRoute(const std::string& installName, routing::Route route);

private:
    process::ApplicationBundle bundleInspector_;
    loader::MachOLoader loader_;
    routing::FrameworkRouter router_;
};

}  // namespace mosaic::runtime
