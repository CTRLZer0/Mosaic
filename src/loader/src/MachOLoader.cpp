#include <mosaic/loader/MachOLoader.h>

#include <mosaic/core/Log.h>

namespace mosaic::loader {

core::Status MachOLoader::loadImage(const std::string& path) {
    core::logMessage(core::LogLevel::Debug, "loader", "loadImage: " + path);
    return core::Status::error(core::StatusCode::Unsupported, "Mach-O mapping not implemented yet");
}

Architecture hostArchitecture() {
#if defined(__aarch64__)
#  if defined(__ARM_FEATURE_PAC_DEFAULT)
    return Architecture::Arm64e;
#  else
    return Architecture::Arm64;
#  endif
#else
    return Architecture::Arm64;
#endif
}

}  // namespace mosaic::loader
