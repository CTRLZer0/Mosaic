#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>

#include <Arm32State.h>
#include <mosaic/core/Status.h>

namespace mosaic::legacy32 {

class AOT32MemoryArena;
class Legacy32GuestHeap;

class Legacy32LocaleRuntime final {
public:
    Legacy32LocaleRuntime(AOT32MemoryArena& memory, Legacy32GuestHeap& heap)
        : memory_(memory), heap_(heap) {}

    bool handles(std::string_view symbol) const;
    core::Status invoke(std::string_view symbol, Arm32State& state);

private:
    struct Locale {
        std::string name;
        bool utf8 = true;
    };

    struct DecodeResult {
        uint32_t codepoint = 0U;
        size_t consumed = 0U;
        bool incomplete = false;
        bool valid = false;
    };

    DecodeResult decodeUtf8(uint32_t address, size_t available) const;
    core::Status encodeUtf8(uint32_t codepoint, uint8_t out[4], size_t& length) const;
    core::Status readGuestU32(uint32_t address, uint32_t& value) const;
    core::Status writeGuestU32(uint32_t address, uint32_t value);
    core::Status readStackWord(const Arm32State& state, uint32_t offset, uint32_t& value) const;

    core::Status invokeMbToWc(bool restartable, bool explicitLocale, Arm32State& state);
    core::Status invokeWcToMb(bool explicitLocale, Arm32State& state);
    core::Status invokeMbsToWcs(bool boundedInput, Arm32State& state);
    core::Status invokeWcsToMbs(Arm32State& state);
    core::Status invokeLocaleLifecycle(std::string_view symbol, Arm32State& state);
    core::Status invokeWideCollation(std::string_view symbol, Arm32State& state);

    AOT32MemoryArena& memory_;
    Legacy32GuestHeap& heap_;
    std::unordered_map<uint32_t, Locale> locales_;
    uint32_t currentLocale_ = 0U;
};

} // namespace mosaic::legacy32
