#pragma once

#include <string>
#include <string_view>
#include <vector>

#include <mosaic/core/Status.h>

namespace mosaic::foundation {

class FoundationOverlay {
  public:
    static void apply();
    static bool hasOverride(std::string_view className);
    static core::Status setGuestMainBundle(std::string_view bundlePath);
    static core::Status setGuestProcessArguments(const std::vector<std::string>& arguments);
};

} // namespace mosaic::foundation
