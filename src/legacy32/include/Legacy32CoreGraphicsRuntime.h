#pragma once

#include <cstdint>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <mosaic/core/Status.h>
#include <Arm32State.h>

namespace mosaic::legacy32 {

class AOT32MemoryArena;

enum class Legacy32CoreGraphicsPixelFormat : uint8_t {
    XRGB1555LE,
    RGBA8888,
};

struct Legacy32CoreGraphicsSurface {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t bytesPerRow = 0;
    Legacy32CoreGraphicsPixelFormat format = Legacy32CoreGraphicsPixelFormat::RGBA8888;
    std::vector<uint8_t> bytes;
};

class Legacy32CoreGraphicsRuntime final {
public:
    explicit Legacy32CoreGraphicsRuntime(AOT32MemoryArena& memory) : memory_(memory) {}

    bool handles(std::string_view symbol) const;
    core::Status invoke(std::string_view symbol, Arm32State& state);
    bool ownsHandle(uint32_t handle) const;
    bool release(uint32_t handle);
    core::Status snapshotImage(uint32_t image, Legacy32CoreGraphicsSurface& surface) const;

private:
    enum class ColorSpaceKind : uint8_t { DeviceRGB, Indexed };
    struct ColorSpace {
        ColorSpaceKind kind = ColorSpaceKind::DeviceRGB;
        uint32_t base = 0;
        uint32_t lastIndex = 0;
        std::vector<uint8_t> table;
        uint32_t refs = 1;
    };
    struct DataProvider {
        uint32_t data = 0;
        uint32_t size = 0;
        uint32_t releaseCallback = 0;
        uint32_t refs = 1;
    };
    struct BitmapContext {
        uint32_t data = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t bitsPerComponent = 0;
        uint32_t bytesPerRow = 0;
        uint32_t bitmapInfo = 0;
        uint32_t colorSpace = 0;
        uint32_t refs = 1;
    };
    struct Image {
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t bitsPerComponent = 0;
        uint32_t bitsPerPixel = 0;
        uint32_t bytesPerRow = 0;
        uint32_t bitmapInfo = 0;
        uint32_t colorSpace = 0;
        uint32_t provider = 0;
        uint32_t bitmapContext = 0;
        uint32_t refs = 1;
    };

    core::Status allocateHandle(uint32_t& handle);
    core::Status readStackU32(const Arm32State& state, uint32_t offset, uint32_t& value) const;
    void retainColorSpace(uint32_t handle);
    void retainProvider(uint32_t handle);
    void releaseColorSpace(uint32_t handle);
    void releaseProvider(uint32_t handle);
    void releaseContext(uint32_t handle);
    void releaseImage(uint32_t handle);

    core::Status snapshotBitmapContext(const BitmapContext& context,
                                       Legacy32CoreGraphicsSurface& surface) const;
    core::Status snapshotCreatedImage(const Image& image,
                                      Legacy32CoreGraphicsSurface& surface) const;

    AOT32MemoryArena& memory_;
    std::unordered_map<uint32_t, ColorSpace> colorSpaces_;
    std::unordered_map<uint32_t, DataProvider> providers_;
    std::unordered_map<uint32_t, BitmapContext> bitmapContexts_;
    std::unordered_map<uint32_t, Image> images_;
    std::vector<uint32_t> freeHandles_;
    uint32_t nextHandle_ = 0xf0ff0efcU;
};

}  // namespace mosaic::legacy32
