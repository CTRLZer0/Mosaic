#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace mosaic::launchservices {

struct ApplicationRecord {
    std::string bundleIdentifier;
    std::string displayName;
};

class LaunchServices {
public:
    void registerApplication(const ApplicationRecord& record);
    void registerURLScheme(std::string_view urlScheme, std::string_view bundleIdentifier);
    std::optional<ApplicationRecord> applicationForURLScheme(std::string_view urlScheme) const;

private:
    std::map<std::string, ApplicationRecord> records_;
    std::map<std::string, std::string> schemeHandlers_;
};

}  // namespace mosaic::launchservices
