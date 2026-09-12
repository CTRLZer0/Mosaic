#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

#include <mosaic/loader/MachOLoader.h>

namespace mosaic::loader {

#if defined(__APPLE__)
class AppleProtectedImageMaterializer final : public ProtectedImageMaterializer {
  public:
    using RemapFunction = int (*)(void*, size_t, uint32_t, int, int);

    AppleProtectedImageMaterializer();
    explicit AppleProtectedImageMaterializer(RemapFunction remapFunction);

    core::Status materializeEncryptedRange(std::string_view path, const ImageInfo& image,
                                           uint64_t fileOffset,
                                           std::span<const uint8_t> protectedBytes,
                                           std::span<uint8_t> destination) const override;

  private:
    RemapFunction remapFunction_ = nullptr;
};
#endif

/// Returns the host OS protected-image backend when one is available.
/// Unsupported hosts intentionally return an empty pointer rather than
/// attempting to interpret encrypted bytes in userspace.
std::shared_ptr<const ProtectedImageMaterializer> makeHostProtectedImageMaterializer();

} // namespace mosaic::loader
