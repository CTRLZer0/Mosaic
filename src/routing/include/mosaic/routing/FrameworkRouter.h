#pragma once

#include <map>
#include <optional>
#include <string>

namespace mosaic::routing {

struct Route {
    std::string targetInstallName;
    bool forwardsToHost = false;
};

class FrameworkRouter {
public:
    void addRoute(const std::string& installName, Route route);
    std::optional<Route> resolve(const std::string& installName) const;

private:
    std::map<std::string, Route> routes_;
};

}  // namespace mosaic::routing
