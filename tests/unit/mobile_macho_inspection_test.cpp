#include <packaging/macho/MosaicMachOInspection.h>

#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string_view>
#include <vector>

namespace macho = mosaic::mobile::macho_inspection;

static size_t align8(size_t value) {
    return (value + 7u) & ~size_t{7u};
}

static std::vector<uint8_t> dylibImage(std::string_view identity, uint32_t currentVersion) {
    const size_t commandSize = align8(sizeof(dylib_command) + identity.size() + 1u);
    std::vector<uint8_t> image(sizeof(mach_header_64) + commandSize, 0);
    mach_header_64 header{};
    header.magic = MH_MAGIC_64;
    header.cputype = CPU_TYPE_ARM64;
    header.filetype = MH_DYLIB;
    header.ncmds = 1;
    header.sizeofcmds = static_cast<uint32_t>(commandSize);
    std::memcpy(image.data(), &header, sizeof(header));

    dylib_command command{};
    command.cmd = LC_ID_DYLIB;
    command.cmdsize = static_cast<uint32_t>(commandSize);
    command.dylib.name.offset = sizeof(dylib_command);
    command.dylib.current_version = currentVersion;
    const size_t commandOffset = sizeof(mach_header_64);
    std::memcpy(image.data() + commandOffset, &command, sizeof(command));
    std::memcpy(image.data() + commandOffset + sizeof(command), identity.data(), identity.size());
    return image;
}

static std::vector<uint8_t> malformedMisalignedCommands() {
    const size_t commandsSize = 9u + sizeof(load_command);
    std::vector<uint8_t> image(sizeof(mach_header_64) + commandsSize, 0);
    mach_header_64 header{};
    header.magic = MH_MAGIC_64;
    header.cputype = CPU_TYPE_ARM64;
    header.filetype = MH_DYLIB;
    header.ncmds = 2;
    header.sizeofcmds = static_cast<uint32_t>(commandsSize);
    std::memcpy(image.data(), &header, sizeof(header));

    load_command first{};
    first.cmd = LC_UUID;
    first.cmdsize = 9;
    std::memcpy(image.data() + sizeof(header), &first, sizeof(first));
    load_command second{};
    second.cmd = LC_LOAD_DYLIB;
    second.cmdsize = sizeof(load_command);
    std::memcpy(image.data() + sizeof(header) + 9u, &second, sizeof(second));
    return image;
}

int main() {
    constexpr uint32_t kQtVersion = (6u << 16u) | (5u << 8u) | 2u;
    const auto qtCore = dylibImage("@rpath/QtCore.framework/Versions/A/QtCore", kQtVersion);
    const auto qcocoa = dylibImage("@rpath/platforms/libqcocoa.dylib", 0);

    const auto qtRange = macho::arm64Slice(qtCore);
    assert(qtRange.has_value() && qtRange->offset == 0 && qtRange->size == qtCore.size());
    const auto detectedVersion = macho::qtCoreCurrentVersion(qtCore);
    assert(detectedVersion.has_value() && *detectedVersion == kQtVersion);
    assert(macho::isQCocoa(qcocoa));
    assert(macho::hasValidDylibIdentifier(qcocoa));

    std::vector<uint8_t> misalignedStorage(qtCore.size() + 1u, 0);
    std::memcpy(misalignedStorage.data() + 1u, qtCore.data(), qtCore.size());
    const std::span<const uint8_t> misaligned(misalignedStorage.data() + 1u, qtCore.size());
    assert(macho::arm64Slice(misaligned).has_value());
    assert(macho::qtCoreCurrentVersion(misaligned) == kQtVersion);

    const auto malformed = malformedMisalignedCommands();
    assert(!macho::qtCoreCurrentVersion(malformed).has_value());
    assert(!macho::isQCocoa(malformed));
    assert(!macho::hasValidDylibIdentifier(malformed));
    std::cout << "mobile Mach-O inspection security contracts passed\n";
    return 0;
}
