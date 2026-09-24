#include <AOT32MemoryArena.h>
#include <Legacy32GuestHeap.h>
#include <Legacy32LocaleRuntime.h>

#include <array>
#include <cassert>
#include <cstdint>

using namespace mosaic::legacy32;

namespace {
constexpr uint32_t kData = 0x24000000U;
constexpr uint32_t kStack = 0x24010000U;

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
} // namespace

int main() {
    AOT32MemoryArena memory;
    assert(memory.reserve());
    const uint32_t page = static_cast<uint32_t>(memory.hostPageSize());
    assert(memory.mapDataRegion(kData, page, MemoryAccess::Read | MemoryAccess::Write));
    assert(memory.mapDataRegion(kStack, page, MemoryAccess::Read | MemoryAccess::Write));

    Legacy32GuestHeap heap(memory);
    Legacy32LocaleRuntime runtime(memory, heap);

    Arm32State state{};
    state.r[2] = 6U;
    assert(runtime.invoke("mbtowc_l", state));
    assert(state.r[0] == 0U);

    const std::array<uint8_t, 4> euro{{0xE2U, 0x82U, 0xACU, 0U}};
    assert(memory.write(kData, euro));
    state = {};
    state.r[0] = kData + 0x40U;
    state.r[1] = kData;
    state.r[2] = 4U;
    assert(runtime.invoke("mbtowc_l", state));
    assert(state.r[0] == 3U);
    assert(readU32(memory, kData + 0x40U) == 0x20ACU);

    state = {};
    state.r[0] = kData + 0x80U;
    state.r[1] = 0x20ACU;
    assert(runtime.invoke("wcrtomb_l", state));
    assert(state.r[0] == 3U);
    std::array<uint8_t, 3> encoded{};
    const std::array<uint8_t, 3> expectedEuro{{0xE2U, 0x82U, 0xACU}};
    assert(memory.read(kData + 0x80U, encoded));
    assert(encoded == expectedEuro);

    const std::array<uint8_t, 5> text{{'A', 0xE2U, 0x82U, 0xACU, 0U}};
    assert(memory.write(kData + 0x100U, text));
    writeU32(memory, kData + 0x180U, kData + 0x100U);
    state = {};
    state.sp = kStack;
    state.r[0] = kData + 0x200U;
    state.r[1] = kData + 0x180U;
    state.r[2] = 8U;
    assert(runtime.invoke("mbsrtowcs_l", state));
    assert(state.r[0] == 2U);
    assert(readU32(memory, kData + 0x200U) == static_cast<uint32_t>('A'));
    assert(readU32(memory, kData + 0x204U) == 0x20ACU);
    assert(readU32(memory, kData + 0x208U) == 0U);
    assert(readU32(memory, kData + 0x180U) == 0U);

    const std::array<uint8_t, 8> localeName{{'C','.', 'U','T','F','-','8',0}};
    assert(memory.write(kData + 0x300U, localeName));
    state = {};
    state.r[0] = 1U;
    state.r[1] = kData + 0x300U;
    assert(runtime.invoke("newlocale", state));
    const uint32_t locale = state.r[0];
    assert(locale != 0U);

    state = {};
    state.r[0] = locale;
    assert(runtime.invoke("uselocale", state));
    assert(state.r[0] == 0U);
    state = {};
    assert(runtime.invoke("uselocale", state));
    assert(state.r[0] == locale);

    state = {};
    state.r[0] = locale;
    assert(runtime.invoke("freelocale", state));
    return 0;
}
