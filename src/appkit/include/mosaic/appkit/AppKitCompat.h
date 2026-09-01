#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>

#include <mosaic/core/Status.h>

namespace mosaic::appkit {

struct ClassMapping {
    std::string macOSClass;
    std::string iOSClass;
};

enum class PresentationBackend {
    Headless,
    UIKit,
};

class AppKitCompat {
public:
    AppKitCompat();

    void registerMapping(std::string_view macClass, std::string_view iOSClass);
    std::optional<ClassMapping> mappingFor(std::string_view macClass) const;
    core::Status initializeRuntime() const;
    std::optional<uint64_t> symbolAddressFor(std::string_view symbolName) const;
    PresentationBackend presentationBackend() const;
    size_t presentedWindowCount() const;
    size_t attachedViewCount() const;
    void setHostScene(void* scene) const;

private:
    std::map<std::string, ClassMapping> mappings_;
};

}  // namespace mosaic::appkit
