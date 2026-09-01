#pragma once

#include <memory>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/loader/MappedImage.h>

namespace mosaic::runtime::detail {

core::Status prepareThreadLocalVariables(loader::MappedImage& image,
                                         std::vector<std::shared_ptr<void>>& retainedRuntimeObjects,
                                         bool& prepared);

} // namespace mosaic::runtime::detail
