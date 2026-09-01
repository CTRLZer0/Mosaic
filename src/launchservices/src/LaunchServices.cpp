#include <mosaic/launchservices/LaunchServices.h>

namespace mosaic::launchservices {

void LaunchServices::registerApplication(const ApplicationRecord& record) {
    records_[record.bundleIdentifier] = record;
}

std::optional<ApplicationRecord> LaunchServices::applicationForURLScheme(
    std::string_view urlScheme) const {
    auto it = schemeHandlers_.find(std::string(urlScheme));
    if (it == schemeHandlers_.end()) {
        return std::nullopt;
    }
    auto app = records_.find(it->second);
    if (app == records_.end()) {
        return std::nullopt;
    }
    return app->second;
}

}  // namespace mosaic::launchservices
