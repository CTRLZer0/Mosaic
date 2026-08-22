#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace mosaic::appkit {

struct ClassMapping {
    std::string macOSClass;
    std::string iOSClass;
};

class AppKitCompat {
public:
    void registerMapping(std::string_view macClass, std::string_view iOSClass);
    std::optional<ClassMapping> mappingFor(std::string_view macClass) const;

private:
    std::map<std::string, ClassMapping> mappings_;
};

}  // namespace mosaic::appkit
