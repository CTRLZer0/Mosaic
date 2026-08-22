#pragma once

#include <string_view>

namespace mosaic::foundation {

class FoundationOverlay {
public:
    static void apply();
    static bool hasOverride(std::string_view className);
};

}  // namespace mosaic::foundation
