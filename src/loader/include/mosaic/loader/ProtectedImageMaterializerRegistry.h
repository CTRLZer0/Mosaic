#pragma once

#include <memory>
#include <vector>

#include <mosaic/loader/MachOLoader.h>

namespace mosaic::loader {

class ProtectedImageMaterializerRegistry final : public ProtectedImageMaterializer {
  public:
    void add(std::shared_ptr<const ProtectedImageMaterializer> provider);
    [[nodiscard]] size_t size() const noexcept { return providers_.size(); }
    [[nodiscard]] bool empty() const noexcept { return providers_.empty(); }

    core::Status materializeEncryptedRange(std::string_view path, const ImageInfo& image,
                                           uint64_t fileOffset,
                                           std::span<const uint8_t> protectedBytes,
                                           std::span<uint8_t> destination) const override;

  private:
    std::vector<std::shared_ptr<const ProtectedImageMaterializer>> providers_;
};

std::shared_ptr<const ProtectedImageMaterializer> makeProtectedImageMaterializerRegistry(
    std::vector<std::shared_ptr<const ProtectedImageMaterializer>> providers);

} // namespace mosaic::loader
