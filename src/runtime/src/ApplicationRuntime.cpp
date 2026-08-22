#include <mosaic/runtime/ApplicationRuntime.h>

#include <algorithm>
#include <array>

namespace mosaic::runtime {

namespace {

constexpr std::array<std::string_view, 9> kForwardedFrameworks{
    "Foundation", "CoreFoundation", "CoreGraphics", "QuartzCore", "Metal",
    "Security",   "Network",        "CFNetwork",     "AVFoundation",
};

std::string frameworkInstallName(std::string_view framework) {
    return "/System/Library/Frameworks/" + std::string(framework) + ".framework/" +
           std::string(framework);
}

}  // namespace

bool LaunchPlan::isReady() const {
    return mainImage.type == loader::ImageType::Executable &&
           mainImage.entryPointOffset.has_value() &&
           std::none_of(dependencies.begin(), dependencies.end(), [](const auto& dependency) {
               return dependency.disposition == DependencyDisposition::Unresolved;
           });
}

ApplicationRuntime::ApplicationRuntime() {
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

void ApplicationRuntime::addRoute(const std::string& installName, routing::Route route) {
    router_.addRoute(installName, std::move(route));
}

}  // namespace mosaic::runtime
