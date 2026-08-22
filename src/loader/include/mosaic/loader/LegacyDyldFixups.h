#pragma once

#include <string>

#include <mosaic/core/Status.h>
#include <mosaic/loader/ChainedFixups.h>
#include <mosaic/loader/MappedImage.h>

namespace mosaic::loader {

class LegacyDyldFixups {
public:
    core::Status apply(const std::string& path, MappedImage& image,
                       const SymbolResolver& resolver, ChainedFixupsInfo& out) const;
};

}  // namespace mosaic::loader
