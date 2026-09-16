#include <Legacy32CoreGraphicsRuntime.h>

#include <AOT32MemoryArena.h>
#include <GuestAddressSpace.h>

#include <algorithm>
#include <array>
#include <limits>

namespace mosaic::legacy32 {
namespace {

constexpr uint64_t kMaximumSurfaceBytes = 256ULL * 1024ULL * 1024ULL;
constexpr uint32_t kMinimumHandle = 0xf0ff0004U;

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidArgument, message);
}

core::Status unsupported(std::string_view message) {
    return core::Status::error(core::StatusCode::Unsupported, message);
}

uint32_t decodeU32(std::span<const uint8_t> bytes) {
    uint32_t value = 0;
    for (size_t i = 0; i < std::min<size_t>(4, bytes.size()); ++i)
        value |= static_cast<uint32_t>(bytes[i]) << (i * 8U);
    return value;
}

}  // namespace

bool Legacy32CoreGraphicsRuntime::handles(std::string_view symbol) const {
    return symbol == "CGColorSpaceCreateDeviceRGB" || symbol == "CGColorSpaceCreateIndexed" ||
           symbol == "CGColorSpaceRelease" || symbol == "CGDataProviderCreateWithData" ||
           symbol == "CGDataProviderRelease" || symbol == "CGBitmapContextCreate" ||
           symbol == "CGBitmapContextCreateImage" || symbol == "CGImageCreate" ||
           symbol == "CGImageRetain" || symbol == "CGImageRelease";
}

core::Status Legacy32CoreGraphicsRuntime::allocateHandle(uint32_t& handle) {
    if (!freeHandles_.empty()) {
        handle = freeHandles_.back();
        freeHandles_.pop_back();
        return core::Status::ok();
    }
    if (nextHandle_ < kMinimumHandle)
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "Legacy32 CoreGraphics handle range exhausted");
    handle = nextHandle_;
    nextHandle_ -= 4U;
    return core::Status::ok();
}

core::Status Legacy32CoreGraphicsRuntime::readStackU32(const Arm32State& state, uint32_t offset,
                                                       uint32_t& value) const {
    std::array<uint8_t, 4> bytes{};
    auto status = memory_.read(state.sp + offset, bytes);
    if (!status) return status;
    value = decodeU32(bytes);
    return core::Status::ok();
}

void Legacy32CoreGraphicsRuntime::retainColorSpace(uint32_t handle) {
    if (auto it = colorSpaces_.find(handle); it != colorSpaces_.end()) ++it->second.refs;
}

void Legacy32CoreGraphicsRuntime::retainProvider(uint32_t handle) {
    if (auto it = providers_.find(handle); it != providers_.end()) ++it->second.refs;
}

void Legacy32CoreGraphicsRuntime::releaseColorSpace(uint32_t handle) {
    auto it = colorSpaces_.find(handle);
    if (it == colorSpaces_.end()) return;
    if (--it->second.refs != 0U) return;
    const uint32_t base = it->second.base;
    colorSpaces_.erase(it);
    freeHandles_.push_back(handle);
    if (base != 0U) releaseColorSpace(base);
}

void Legacy32CoreGraphicsRuntime::releaseProvider(uint32_t handle) {
    auto it = providers_.find(handle);
    if (it == providers_.end()) return;
    if (--it->second.refs != 0U) return;
    providers_.erase(it);
    freeHandles_.push_back(handle);
}

void Legacy32CoreGraphicsRuntime::releaseContext(uint32_t handle) {
    auto it = bitmapContexts_.find(handle);
    if (it == bitmapContexts_.end()) return;
    if (--it->second.refs != 0U) return;
    const uint32_t colorSpace = it->second.colorSpace;
    bitmapContexts_.erase(it);
    freeHandles_.push_back(handle);
    if (colorSpace != 0U) releaseColorSpace(colorSpace);
}

void Legacy32CoreGraphicsRuntime::releaseImage(uint32_t handle) {
    auto it = images_.find(handle);
    if (it == images_.end()) return;
    if (--it->second.refs != 0U) return;
    const Image image = it->second;
    images_.erase(it);
    freeHandles_.push_back(handle);
    if (image.bitmapContext != 0U) releaseContext(image.bitmapContext);
    if (image.provider != 0U) releaseProvider(image.provider);
    if (image.colorSpace != 0U) releaseColorSpace(image.colorSpace);
}

bool Legacy32CoreGraphicsRuntime::ownsHandle(uint32_t handle) const {
    return colorSpaces_.contains(handle) || providers_.contains(handle) ||
           bitmapContexts_.contains(handle) || images_.contains(handle);
}

bool Legacy32CoreGraphicsRuntime::release(uint32_t handle) {
    if (images_.contains(handle)) {
        releaseImage(handle);
        return true;
    }
    if (bitmapContexts_.contains(handle)) {
        releaseContext(handle);
        return true;
    }
    if (providers_.contains(handle)) {
        releaseProvider(handle);
        return true;
    }
    if (colorSpaces_.contains(handle)) {
        releaseColorSpace(handle);
        return true;
    }
    return false;
}

core::Status Legacy32CoreGraphicsRuntime::invoke(std::string_view symbol, Arm32State& state) {
    if (symbol == "CGColorSpaceCreateDeviceRGB") {
        uint32_t handle = 0;
        auto status = allocateHandle(handle);
        if (!status) return status;
        colorSpaces_[handle] = ColorSpace{};
        state.r[0] = handle;
        return core::Status::ok();
    }
    if (symbol == "CGColorSpaceCreateIndexed") {
        const uint32_t base = state.r[0];
        const uint32_t lastIndex = state.r[1];
        const uint32_t tableAddress = state.r[2];
        const auto baseIt = colorSpaces_.find(base);
        if (baseIt == colorSpaces_.end() || baseIt->second.kind != ColorSpaceKind::DeviceRGB)
            return invalid("CGColorSpaceCreateIndexed received an unknown RGB base space");
        if (lastIndex > 255U || tableAddress == 0U)
            return invalid("CGColorSpaceCreateIndexed received an invalid palette");
        const size_t tableSize = (static_cast<size_t>(lastIndex) + 1U) * 3U;
        auto status = memory_.validate(tableAddress, tableSize, MemoryAccess::Read);
        if (!status) return status;
        std::vector<uint8_t> table(tableSize);
        status = memory_.read(tableAddress, table);
        if (!status) return status;
        uint32_t handle = 0;
        status = allocateHandle(handle);
        if (!status) return status;
        retainColorSpace(base);
        colorSpaces_[handle] = {ColorSpaceKind::Indexed, base, lastIndex, std::move(table), 1U};
        state.r[0] = handle;
        return core::Status::ok();
    }
    if (symbol == "CGColorSpaceRelease") {
        releaseColorSpace(state.r[0]);
        return core::Status::ok();
    }

    if (symbol == "CGDataProviderCreateWithData") {
        const uint32_t data = state.r[1];
        const uint32_t size = state.r[2];
        const uint32_t releaseCallback = state.r[3];
        if ((data == 0U && size != 0U) || size > kMaximumSurfaceBytes)
            return invalid("CGDataProviderCreateWithData received an invalid data range");
        if (releaseCallback != 0U)
            return unsupported("CGDataProviderCreateWithData release callbacks are not implemented");
        if (size != 0U) {
            auto status = memory_.validate(data, size, MemoryAccess::Read);
            if (!status) return status;
        }
        uint32_t handle = 0;
        auto status = allocateHandle(handle);
        if (!status) return status;
        providers_[handle] = {data, size, releaseCallback, 1U};
        state.r[0] = handle;
        return core::Status::ok();
    }
    if (symbol == "CGDataProviderRelease") {
        releaseProvider(state.r[0]);
        return core::Status::ok();
    }
    if (symbol == "CGBitmapContextCreate") {
        uint32_t bytesPerRow = 0, colorSpace = 0, bitmapInfo = 0;
        auto status = readStackU32(state, 0U, bytesPerRow);
        if (!status) return status;
        status = readStackU32(state, 4U, colorSpace);
        if (!status) return status;
        status = readStackU32(state, 8U, bitmapInfo);
        if (!status) return status;
        const uint32_t data = state.r[0];
        const uint32_t width = state.r[1];
        const uint32_t height = state.r[2];
        const uint32_t bitsPerComponent = state.r[3];
        if (data == 0U || width == 0U || height == 0U || bytesPerRow == 0U ||
            width > 16384U || height > 16384U || bitsPerComponent == 0U ||
            bitsPerComponent > 16U)
            return invalid("CGBitmapContextCreate received invalid geometry");
        const uint64_t byteCount = static_cast<uint64_t>(bytesPerRow) * height;
        if (byteCount > kMaximumSurfaceBytes)
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "CGBitmapContextCreate exceeds safety limit");
        status = memory_.validate(data, static_cast<size_t>(byteCount), MemoryAccess::Read);
        if (!status) return status;
        if (colorSpace != 0U && !colorSpaces_.contains(colorSpace))
            return invalid("CGBitmapContextCreate received an unknown color space");
        uint32_t handle = 0;
        status = allocateHandle(handle);
        if (!status) return status;
        if (colorSpace != 0U) retainColorSpace(colorSpace);
        bitmapContexts_[handle] =
            {data, width, height, bitsPerComponent, bytesPerRow, bitmapInfo, colorSpace, 1U};
        state.r[0] = handle;
        return core::Status::ok();
    }

    if (symbol == "CGBitmapContextCreateImage") {
        const uint32_t context = state.r[0];
        if (!bitmapContexts_.contains(context))
            return invalid("CGBitmapContextCreateImage received an unknown context");
        uint32_t handle = 0;
        auto status = allocateHandle(handle);
        if (!status) return status;
        ++bitmapContexts_[context].refs;
        Image image;
        image.bitmapContext = context;
        images_[handle] = image;
        state.r[0] = handle;
        return core::Status::ok();
    }

    if (symbol == "CGImageCreate") {
        uint32_t bytesPerRow = 0, colorSpace = 0, bitmapInfo = 0, provider = 0;
        auto status = readStackU32(state, 0U, bytesPerRow);
        if (!status) return status;
        status = readStackU32(state, 4U, colorSpace);
        if (!status) return status;
        status = readStackU32(state, 8U, bitmapInfo);
        if (!status) return status;
        status = readStackU32(state, 12U, provider);
        if (!status) return status;
        uint32_t decode = 0, shouldInterpolate = 0, intent = 0;
        status = readStackU32(state, 16U, decode);
        if (!status) return status;
        status = readStackU32(state, 20U, shouldInterpolate);
        if (!status) return status;
        status = readStackU32(state, 24U, intent);
        if (!status) return status;
        (void)shouldInterpolate;
        (void)intent;
        if (decode != 0U)
            return unsupported("CGImageCreate custom decode arrays are not implemented");
        if (!colorSpaces_.contains(colorSpace) || !providers_.contains(provider))
            return invalid("CGImageCreate received an unknown color space or provider");
        if (state.r[0] == 0U || state.r[1] == 0U || state.r[0] > 16384U ||
            state.r[1] > 16384U || state.r[2] == 0U || state.r[3] == 0U ||
            bytesPerRow == 0U)
            return invalid("CGImageCreate received invalid geometry");
        const uint64_t byteCount = static_cast<uint64_t>(bytesPerRow) * state.r[1];
        if (byteCount > kMaximumSurfaceBytes || byteCount > providers_.at(provider).size)
            return invalid("CGImageCreate exceeds its data provider");
        uint32_t handle = 0;
        status = allocateHandle(handle);
        if (!status) return status;
        retainColorSpace(colorSpace);
        retainProvider(provider);
        Image image;
        image.width = state.r[0];
        image.height = state.r[1];
        image.bitsPerComponent = state.r[2];
        image.bitsPerPixel = state.r[3];
        image.bytesPerRow = bytesPerRow;
        image.bitmapInfo = bitmapInfo;
        image.colorSpace = colorSpace;
        image.provider = provider;
        images_[handle] = image;
        state.r[0] = handle;
        return core::Status::ok();
    }
    if (symbol == "CGImageRetain") {
        if (auto it = images_.find(state.r[0]); it != images_.end()) ++it->second.refs;
        return core::Status::ok();
    }
    if (symbol == "CGImageRelease") {
        releaseImage(state.r[0]);
        return core::Status::ok();
    }
    return unsupported("Legacy32 CoreGraphics symbol is not implemented");
}

core::Status Legacy32CoreGraphicsRuntime::snapshotBitmapContext(
    const BitmapContext& context, Legacy32CoreGraphicsSurface& surface) const {
    if (context.bitsPerComponent != 5U || context.width == 0U || context.height == 0U ||
        context.bytesPerRow < context.width * 2U)
        return unsupported("Legacy32 bitmap context format is not supported");
    const uint64_t byteCount = static_cast<uint64_t>(context.bytesPerRow) * context.height;
    if (byteCount == 0U || byteCount > kMaximumSurfaceBytes)
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "Legacy32 bitmap surface exceeds safety limit");
    auto status = memory_.validate(context.data, static_cast<size_t>(byteCount), MemoryAccess::Read);
    if (!status) return status;
    surface = {};
    surface.width = context.width;
    surface.height = context.height;
    surface.bytesPerRow = context.bytesPerRow;
    surface.format = Legacy32CoreGraphicsPixelFormat::XRGB1555LE;
    surface.bytes.resize(static_cast<size_t>(byteCount));
    return memory_.read(context.data, surface.bytes);
}

core::Status Legacy32CoreGraphicsRuntime::snapshotCreatedImage(
    const Image& image, Legacy32CoreGraphicsSurface& surface) const {
    const auto providerIt = providers_.find(image.provider);
    const auto colorSpaceIt = colorSpaces_.find(image.colorSpace);
    if (providerIt == providers_.end() || colorSpaceIt == colorSpaces_.end())
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Legacy32 CGImage lost its provider or color space");
    const ColorSpace& colorSpace = colorSpaceIt->second;
    if (colorSpace.kind != ColorSpaceKind::Indexed)
        return unsupported("Legacy32 CGImage currently requires an indexed color space");
    if (image.bitsPerPixel != 1U && image.bitsPerPixel != 8U)
        return unsupported("Legacy32 indexed CGImage supports only 1-bit and 8-bit pixels");
    if (image.bitsPerComponent != image.bitsPerPixel)
        return unsupported("Legacy32 indexed CGImage uses unsupported component packing");
    const uint64_t sourceBytes = static_cast<uint64_t>(image.bytesPerRow) * image.height;
    const uint64_t outputBytes = static_cast<uint64_t>(image.width) * image.height * 4U;
    if (sourceBytes == 0U || sourceBytes > providerIt->second.size ||
        outputBytes > kMaximumSurfaceBytes || outputBytes > std::numeric_limits<size_t>::max())
        return invalid("Legacy32 CGImage surface size is invalid");
    auto status = memory_.validate(providerIt->second.data, static_cast<size_t>(sourceBytes),
                                   MemoryAccess::Read);
    if (!status) return status;
    std::vector<uint8_t> source(static_cast<size_t>(sourceBytes));
    status = memory_.read(providerIt->second.data, source);
    if (!status) return status;

    surface = {};
    surface.width = image.width;
    surface.height = image.height;
    surface.bytesPerRow = image.width * 4U;
    surface.format = Legacy32CoreGraphicsPixelFormat::RGBA8888;
    surface.bytes.resize(static_cast<size_t>(outputBytes));
    for (uint32_t y = 0; y < image.height; ++y) {
        const uint8_t* row = source.data() + static_cast<size_t>(y) * image.bytesPerRow;
        uint8_t* out = surface.bytes.data() + static_cast<size_t>(y) * surface.bytesPerRow;
        for (uint32_t x = 0; x < image.width; ++x) {
            const uint32_t index = image.bitsPerPixel == 1U
                                       ? ((row[x >> 3U] >> (7U - (x & 7U))) & 1U)
                                       : row[x];
            if (index > colorSpace.lastIndex)
                return invalid("Legacy32 CGImage pixel exceeds indexed palette");
            const size_t palette = static_cast<size_t>(index) * 3U;
            out[x * 4U + 0U] = colorSpace.table[palette + 0U];
            out[x * 4U + 1U] = colorSpace.table[palette + 1U];
            out[x * 4U + 2U] = colorSpace.table[palette + 2U];
            out[x * 4U + 3U] = 0xffU;
        }
    }
    return core::Status::ok();
}

core::Status Legacy32CoreGraphicsRuntime::snapshotImage(
    uint32_t image, Legacy32CoreGraphicsSurface& surface) const {
    const auto it = images_.find(image);
    if (it == images_.end())
        return invalid("Legacy32 CoreGraphics image handle is unknown");
    if (it->second.bitmapContext != 0U) {
        const auto context = bitmapContexts_.find(it->second.bitmapContext);
        if (context == bitmapContexts_.end())
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Legacy32 bitmap image lost its context");
        return snapshotBitmapContext(context->second, surface);
    }
    return snapshotCreatedImage(it->second, surface);
}

}  // namespace mosaic::legacy32
