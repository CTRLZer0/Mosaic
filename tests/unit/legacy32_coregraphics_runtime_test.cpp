#include <AOT32MemoryArena.h>
#include <Legacy32CoreGraphicsRuntime.h>

#include <array>
#include <cassert>
#include <cstdint>
#include <span>

using namespace mosaic::legacy32;

namespace {
constexpr uint32_t kData = 0x22000000U;
constexpr uint32_t kStack = 0x22010000U;

void writeU32(AOT32MemoryArena& memory, uint32_t address, uint32_t value) {
    std::array<uint8_t, 4> bytes{
        static_cast<uint8_t>(value), static_cast<uint8_t>(value >> 8U),
        static_cast<uint8_t>(value >> 16U), static_cast<uint8_t>(value >> 24U)};
    assert(memory.write(address, bytes));
}

uint32_t deviceRGB(Legacy32CoreGraphicsRuntime& runtime) {
    Arm32State state{};
    assert(runtime.invoke("CGColorSpaceCreateDeviceRGB", state));
    assert(state.r[0] != 0U);
    return state.r[0];
}
}  // namespace

int main() {
    AOT32MemoryArena memory;
    assert(memory.reserve());
    const uint32_t hostPage = static_cast<uint32_t>(memory.hostPageSize());
    assert(hostPage != 0U);
    assert(memory.mapDataRegion(kData, hostPage, MemoryAccess::Read | MemoryAccess::Write));
    assert(memory.mapDataRegion(kStack, hostPage, MemoryAccess::Read | MemoryAccess::Write));
    Legacy32CoreGraphicsRuntime runtime(memory);

    // Mini vMac path: 1-bit indexed image expanded to RGBA8888.
    const uint32_t rgb = deviceRGB(runtime);
    const std::array<uint8_t, 6> palette{0, 0, 0, 255, 255, 255};
    assert(memory.write(kData, palette));
    Arm32State state{};
    state.r[0] = rgb;
    state.r[1] = 1U;
    state.r[2] = kData;
    assert(runtime.invoke("CGColorSpaceCreateIndexed", state));
    const uint32_t indexed = state.r[0];

    const std::array<uint8_t, 2> mono{0x80U, 0x40U};
    assert(memory.write(kData + 0x100U, mono));
    state = {};
    state.r[1] = kData + 0x100U;
    state.r[2] = mono.size();
    assert(runtime.invoke("CGDataProviderCreateWithData", state));
    const uint32_t provider = state.r[0];

    state = {};
    state.sp = kStack;
    state.r[0] = 8U;
    state.r[1] = 2U;
    state.r[2] = 1U;
    state.r[3] = 1U;
    writeU32(memory, kStack + 0U, 1U);
    writeU32(memory, kStack + 4U, indexed);
    writeU32(memory, kStack + 8U, 0U);
    writeU32(memory, kStack + 12U, provider);
    writeU32(memory, kStack + 16U, 0U);
    writeU32(memory, kStack + 20U, 0U);
    writeU32(memory, kStack + 24U, 0U);
    assert(runtime.invoke("CGImageCreate", state));
    const uint32_t indexedImage = state.r[0];

    Legacy32CoreGraphicsSurface surface;
    assert(runtime.snapshotImage(indexedImage, surface));
    assert(surface.format == Legacy32CoreGraphicsPixelFormat::RGBA8888);
    assert(surface.width == 8U && surface.height == 2U && surface.bytesPerRow == 32U);
    assert(surface.bytes.size() == 64U);
    // 0x80: first pixel white, second black. 0x40: second pixel white.
    assert(surface.bytes[0] == 255U && surface.bytes[1] == 255U &&
           surface.bytes[2] == 255U && surface.bytes[3] == 255U);
    assert(surface.bytes[4] == 0U && surface.bytes[5] == 0U &&
           surface.bytes[6] == 0U && surface.bytes[7] == 255U);
    const size_t secondRow = 32U;
    assert(surface.bytes[secondRow + 0U] == 0U);
    assert(surface.bytes[secondRow + 4U] == 255U);

    state = {};
    state.r[0] = indexedImage;
    assert(runtime.invoke("CGImageRelease", state));
    state.r[0] = provider;
    assert(runtime.invoke("CGDataProviderRelease", state));
    state.r[0] = indexed;
    assert(runtime.invoke("CGColorSpaceRelease", state));
    state.r[0] = rgb;
    assert(runtime.invoke("CGColorSpaceRelease", state));

    // MAME path: bitmap context remains a live RGB555 guest surface.
    const uint32_t rgb555Space = deviceRGB(runtime);
    const std::array<uint8_t, 4> rgb555{0x00U, 0x7cU, 0xe0U, 0x03U};
    assert(memory.write(kData + 0x200U, rgb555));
    state = {};
    state.sp = kStack;
    state.r[0] = kData + 0x200U;
    state.r[1] = 2U;
    state.r[2] = 1U;
    state.r[3] = 5U;
    writeU32(memory, kStack + 0U, 4U);
    writeU32(memory, kStack + 4U, rgb555Space);
    writeU32(memory, kStack + 8U, 0U);
    assert(runtime.invoke("CGBitmapContextCreate", state));
    const uint32_t context = state.r[0];
    state = {};
    state.r[0] = context;
    assert(runtime.invoke("CGBitmapContextCreateImage", state));
    const uint32_t bitmapImage = state.r[0];
    assert(runtime.snapshotImage(bitmapImage, surface));
    assert(surface.format == Legacy32CoreGraphicsPixelFormat::XRGB1555LE);
    assert(surface.width == 2U && surface.height == 1U && surface.bytesPerRow == 4U);
    assert(surface.bytes == std::vector<uint8_t>(rgb555.begin(), rgb555.end()));

    assert(runtime.release(bitmapImage));
    assert(runtime.release(context));
    assert(runtime.release(rgb555Space));
    memory.release();
    return 0;
}
