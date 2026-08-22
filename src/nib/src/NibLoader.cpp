#include <mosaic/nib/NibLoader.h>

namespace mosaic::nib {

core::Status NibLoader::load(const std::string& path, NibArchive& out) {
    out = NibArchive{path};
    return core::Status::error(core::StatusCode::Unsupported,
                               "NIB keyed-archive decoding not implemented yet");
}

core::Status NibLoader::instantiate(const NibArchive& archive) {
    return core::Status::error(core::StatusCode::Unsupported,
                               "object rebinding not implemented yet: " + archive.path);
}

}  // namespace mosaic::nib
