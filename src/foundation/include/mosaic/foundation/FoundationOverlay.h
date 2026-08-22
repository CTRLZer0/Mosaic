#pragma once

#include <string_view>

#include <mosaic/core/Status.h>

namespace mosaic::foundation {

class FoundationOverlay {
  public:
    static void apply();
    static bool hasOverride(std::string_view className);
    static core::Status setGuestMainBundle(std::string_view bundlePath);
};

} // namespace mosaic::foundation
