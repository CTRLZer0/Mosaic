#include <mosaic/loader/ProtectedImageMaterializerRegistry.h>

#include <utility>

namespace mosaic::loader {

void ProtectedImageMaterializerRegistry::add(
    std::shared_ptr<const ProtectedImageMaterializer> provider) {
    if (provider)
        providers_.push_back(std::move(provider));
}

core::Status ProtectedImageMaterializerRegistry::materializeEncryptedRange(
    std::string_view path, const ImageInfo& image, uint64_t fileOffset,
    std::span<const uint8_t> protectedBytes, std::span<uint8_t> destination) const {
    if (providers_.empty()) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "no protected image materializer is available");
    }

    core::Status firstUnsupported = core::Status::error(
        core::StatusCode::Unsupported, "no protected image materializer accepted the image");
    bool capturedUnsupported = false;
    for (const auto& provider : providers_) {
        const auto status = provider->materializeEncryptedRange(path, image, fileOffset,
                                                                protectedBytes, destination);
        if (status)
            return status;
        if (status.code != core::StatusCode::Unsupported)
            return status;
        if (!capturedUnsupported) {
            firstUnsupported = status;
            capturedUnsupported = true;
        }
    }
    return firstUnsupported;
}

std::shared_ptr<const ProtectedImageMaterializer> makeProtectedImageMaterializerRegistry(
    std::vector<std::shared_ptr<const ProtectedImageMaterializer>> providers) {
    auto registry = std::make_shared<ProtectedImageMaterializerRegistry>();
    for (auto& provider : providers)
        registry->add(std::move(provider));
    return registry->empty() ? std::shared_ptr<const ProtectedImageMaterializer>{}
                             : std::move(registry);
}

} // namespace mosaic::loader
