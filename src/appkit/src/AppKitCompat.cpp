#include <mosaic/appkit/AppKitCompat.h>

namespace mosaic::appkit {

void AppKitCompat::registerMapping(std::string_view macClass, std::string_view iOSClass) {
    ClassMapping mapping;
    mapping.macOSClass = std::string(macClass);
    mapping.iOSClass = std::string(iOSClass);
    mappings_[mapping.macOSClass] = std::move(mapping);
}

std::optional<ClassMapping> AppKitCompat::mappingFor(std::string_view macClass) const {
    auto it = mappings_.find(std::string(macClass));
    if (it == mappings_.end()) {
        return std::nullopt;
    }
    return it->second;
}

}  // namespace mosaic::appkit
