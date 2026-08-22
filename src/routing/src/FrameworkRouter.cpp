#include <mosaic/routing/FrameworkRouter.h>

namespace mosaic::routing {

namespace {

std::string canonicalInstallName(std::string_view installName) {
    constexpr std::string_view kFrameworkSuffix = ".framework";
    constexpr std::string_view kVersionsComponent = "/Versions/";
    const auto framework = installName.find(kFrameworkSuffix);
    if (framework == std::string_view::npos) {
        return std::string(installName);
    }
    const auto versions = framework + kFrameworkSuffix.size();
    if (installName.substr(versions, kVersionsComponent.size()) != kVersionsComponent) {
        return std::string(installName);
    }
    const auto versionName = versions + kVersionsComponent.size();
    const auto binary = installName.find('/', versionName);
    if (binary == std::string_view::npos) {
        return std::string(installName);
    }
    return std::string(installName.substr(0, versions)) + std::string(installName.substr(binary));
}

}  // namespace

void FrameworkRouter::addRoute(const std::string& installName, Route route) {
    routes_[canonicalInstallName(installName)] = std::move(route);
}

std::optional<Route> FrameworkRouter::resolve(const std::string& installName) const {
    auto it = routes_.find(canonicalInstallName(installName));
    if (it == routes_.end()) {
        return std::nullopt;
    }
    return it->second;
}

}  // namespace mosaic::routing
