#include <AOT32MemoryArena.h>
#include <Legacy32AudioRuntime.h>
#include <Legacy32GuestHeap.h>

#include <array>
#include <cassert>
#include <cstdint>
#include <span>

using namespace mosaic::legacy32;

namespace {
constexpr uint32_t kData = 0x23000000U;
constexpr uint32_t kStack = 0x23010000U;

void writeU32(AOT32MemoryArena& memory, uint32_t address, uint32_t value) {
    const std::array<uint8_t, 4> bytes{{
        static_cast<uint8_t>(value), static_cast<uint8_t>(value >> 8U),
        static_cast<uint8_t>(value >> 16U), static_cast<uint8_t>(value >> 24U)}};
    assert(memory.write(address, bytes));
}

uint32_t readU32(const AOT32MemoryArena& memory, uint32_t address) {
    std::array<uint8_t, 4> bytes{};
    assert(memory.read(address, bytes));
    return static_cast<uint32_t>(bytes[0]) |
           (static_cast<uint32_t>(bytes[1]) << 8U) |
           (static_cast<uint32_t>(bytes[2]) << 16U) |
           (static_cast<uint32_t>(bytes[3]) << 24U);
}

void writeDescription(AOT32MemoryArena& memory, uint32_t address) {
    writeU32(memory, address + 0U, 0x61756f75U);  // 'auou'
    writeU32(memory, address + 4U, 0x72696f63U);  // 'rioc'
    writeU32(memory, address + 8U, 0x6170706cU);  // 'appl'
    writeU32(memory, address + 12U, 0U);
    writeU32(memory, address + 16U, 0U);
}
}  // namespace

int main() {
    AOT32MemoryArena memory;
    assert(memory.reserve());
    const uint32_t page = static_cast<uint32_t>(memory.hostPageSize());
    assert(page != 0U);
    assert(memory.mapDataRegion(kData, page, MemoryAccess::Read | MemoryAccess::Write));
    assert(memory.mapDataRegion(kStack, page, MemoryAccess::Read | MemoryAccess::Write));

    Legacy32GuestHeap heap(memory);
    Legacy32AudioRuntime runtime(memory, heap);
    writeDescription(memory, kData);

    Arm32State state{};
    state.r[1] = kData;
    assert(runtime.invokeSymbol("AudioComponentFindNext", state));
    const uint32_t component = state.r[0];
    assert(component != 0U);

    state = {};
    state.r[0] = component;
    state.r[1] = kData;
    assert(runtime.invokeSymbol("AudioComponentFindNext", state));
    assert(state.r[0] == 0U);

    state = {};
    state.r[0] = component;
    state.r[1] = kData + 0x40U;
    assert(runtime.invokeSymbol("AudioComponentInstanceNew", state));
    assert(state.r[0] == 0U);
    const uint32_t unit = readU32(memory, kData + 0x40U);
    assert(unit != 0U);

    const std::array<uint8_t, 8> propertyBytes{{1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U}};
    assert(memory.write(kData + 0x80U, propertyBytes));
    state = {};
    state.sp = kStack;
    state.r[0] = unit;
    state.r[1] = 8U;
    state.r[2] = 1U;
    state.r[3] = 0U;
    writeU32(memory, kStack + 0U, kData + 0x80U);
    writeU32(memory, kStack + 4U, static_cast<uint32_t>(propertyBytes.size()));
    assert(runtime.invokeSymbol("AudioUnitSetProperty", state));
    assert(state.r[0] == 0U);

    state = {};
    state.sp = kStack;
    state.r[0] = unit;
    state.r[1] = 8U;
    state.r[2] = 1U;
    state.r[3] = 0U;
    writeU32(memory, kStack + 0U, kData + 0xc0U);
    writeU32(memory, kStack + 4U, kData + 0xc4U);
    assert(runtime.invokeSymbol("AudioUnitGetPropertyInfo", state));
    assert(state.r[0] == 0U);
    assert(readU32(memory, kData + 0xc0U) == propertyBytes.size());

    writeU32(memory, kData + 0xd0U, static_cast<uint32_t>(propertyBytes.size()));
    state = {};
    state.sp = kStack;
    state.r[0] = unit;
    state.r[1] = 8U;
    state.r[2] = 1U;
    state.r[3] = 0U;
    writeU32(memory, kStack + 0U, kData + 0xe0U);
    writeU32(memory, kStack + 4U, kData + 0xd0U);
    assert(runtime.invokeSymbol("AudioUnitGetProperty", state));
    assert(state.r[0] == 0U);
    assert(readU32(memory, kData + 0xd0U) == propertyBytes.size());
    std::array<uint8_t, 8> propertyOut{};
    assert(memory.read(kData + 0xe0U, propertyOut));
    assert(propertyOut == propertyBytes);

    state = {};
    state.r[0] = unit;
    assert(runtime.invokeSymbol("AudioUnitInitialize", state));
    assert(state.r[0] == 0U);
    state = {};
    state.r[0] = unit;
    assert(runtime.invokeSymbol("AudioOutputUnitStart", state));
    assert(state.r[0] == 0U);

    writeU32(memory, kData + 0x100U, 1U);
    writeU32(memory, kData + 0x104U, 2U);
    writeU32(memory, kData + 0x108U, 16U);
    writeU32(memory, kData + 0x10cU, kData + 0x180U);
    const std::array<uint8_t, 16> noise{{1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1}};
    assert(memory.write(kData + 0x180U, noise));

    state = {};
    state.sp = kStack;
    state.r[0] = unit;
    writeU32(memory, kStack + 0U, 4U);
    writeU32(memory, kStack + 4U, kData + 0x100U);
    assert(runtime.invokeSymbol("AudioUnitRender", state));
    assert(state.r[0] == 0U);
    std::array<uint8_t, 16> silence{};
    std::array<uint8_t, 16> rendered{};
    assert(memory.read(kData + 0x180U, rendered));
    assert(rendered == silence);

    state = {};
    state.r[0] = unit;
    assert(runtime.invokeSymbol("AudioOutputUnitStop", state));
    assert(state.r[0] == 0U);
    state = {};
    state.r[0] = unit;
    assert(runtime.invokeSymbol("AudioUnitUninitialize", state));
    assert(state.r[0] == 0U);
    state = {};
    state.r[0] = unit;
    assert(runtime.invokeSymbol("AudioComponentInstanceDispose", state));
    assert(state.r[0] == 0U);

    memory.release();
    return 0;
}
