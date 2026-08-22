#pragma once

#include <string>

#include <mosaic/core/Status.h>

namespace mosaic::nib {

struct NibArchive {
    std::string path;
};

class NibLoader {
public:
    core::Status load(const std::string& path, NibArchive& out);
    core::Status instantiate(const NibArchive& archive);
};

}  // namespace mosaic::nib
