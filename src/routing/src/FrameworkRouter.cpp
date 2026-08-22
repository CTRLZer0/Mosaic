#include <mosaic/routing/FrameworkRouter.h>

namespace mosaic::routing {

void FrameworkRouter::addRoute(const std::string& installName, Route route) {
    routes_[installName] = std::move(route);
}

std::optional<Route> FrameworkRouter::resolve(const std::string& installName) const {
    auto it = routes_.find(installName);
    if (it == routes_.end()) {
        return std::nullopt;
    }
    return it->second;
}

}  // namespace mosaic::routing
