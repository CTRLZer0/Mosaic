#pragma once

#include <mach-o/fat.h>
#include <mach-o/loader.h>
#include <mach/machine.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>

namespace mosaic::mobile::macho_inspection {

struct SliceRange {
    size_t offset = 0;
    size_t size = 0;
};

template <typename T>
inline bool readStruct(std::span<const uint8_t> bytes, size_t offset, T& value) {
    if (offset > bytes.size() || sizeof(T) > bytes.size() - offset)
        return false;
    std::memcpy(&value, bytes.data() + offset, sizeof(T));
    return true;
}

inline uint32_t swap32(uint32_t value) {
    return __builtin_bswap32(value);
}
inline uint64_t swap64(uint64_t value) {
    return __builtin_bswap64(value);
}

inline std::optional<SliceRange> arm64Slice(std::span<const uint8_t> bytes) {
    uint32_t magic = 0;
    if (!readStruct(bytes, 0, magic))
        return std::nullopt;
    if (magic == MH_MAGIC_64) {
        mach_header_64 header{};
        if (!readStruct(bytes, 0, header) || header.cputype != CPU_TYPE_ARM64)
            return std::nullopt;
        return SliceRange{0, bytes.size()};
    }

    const bool fat32 = magic == FAT_MAGIC || magic == FAT_CIGAM;
    const bool fat64 = magic == FAT_MAGIC_64 || magic == FAT_CIGAM_64;
    if (!fat32 && !fat64)
        return std::nullopt;

    fat_header header{};
    if (!readStruct(bytes, 0, header))
        return std::nullopt;
    const bool swapped = magic == FAT_CIGAM || magic == FAT_CIGAM_64;
    const uint32_t count = swapped ? swap32(header.nfat_arch) : header.nfat_arch;
    if (count == 0 || count > 64)
        return std::nullopt;

    const size_t entrySize = fat64 ? sizeof(fat_arch_64) : sizeof(fat_arch);
    if (count > (SIZE_MAX - sizeof(fat_header)) / entrySize)
        return std::nullopt;
    if (sizeof(fat_header) + static_cast<size_t>(count) * entrySize > bytes.size())
        return std::nullopt;

    for (uint32_t index = 0; index < count; ++index) {
        const size_t entryOffset = sizeof(fat_header) + static_cast<size_t>(index) * entrySize;
        uint32_t cpu = 0;
        uint64_t offset = 0;
        uint64_t size = 0;
        if (fat64) {
            fat_arch_64 arch{};
            if (!readStruct(bytes, entryOffset, arch))
                return std::nullopt;
            cpu = swapped ? swap32(arch.cputype) : arch.cputype;
            offset = swapped ? swap64(arch.offset) : arch.offset;
            size = swapped ? swap64(arch.size) : arch.size;
        } else {
            fat_arch arch{};
            if (!readStruct(bytes, entryOffset, arch))
                return std::nullopt;
            cpu = swapped ? swap32(arch.cputype) : arch.cputype;
            offset = swapped ? swap32(arch.offset) : arch.offset;
            size = swapped ? swap32(arch.size) : arch.size;
        }
        if (cpu != CPU_TYPE_ARM64 || offset > bytes.size() || size > bytes.size() - offset)
            continue;
        return SliceRange{static_cast<size_t>(offset), static_cast<size_t>(size)};
    }
    return std::nullopt;
}

struct CommandTable {
    std::span<const uint8_t> bytes;
    mach_header_64 header{};
    size_t begin = 0;
    size_t end = 0;
};

inline std::optional<CommandTable> commandTable(std::span<const uint8_t> bytes) {
    CommandTable table{bytes};
    if (!readStruct(bytes, 0, table.header) || table.header.magic != MH_MAGIC_64 ||
        table.header.cputype != CPU_TYPE_ARM64 ||
        table.header.sizeofcmds > bytes.size() - sizeof(mach_header_64)) {
        return std::nullopt;
    }
    table.begin = sizeof(mach_header_64);
    table.end = table.begin + table.header.sizeofcmds;
    return table;
}

inline bool readLoadCommand(const CommandTable& table, size_t offset, load_command& command) {
    if (offset < table.begin || offset > table.end || !readStruct(table.bytes, offset, command))
        return false;
    const size_t remaining = table.end - offset;
    return command.cmdsize >= sizeof(load_command) && command.cmdsize <= remaining &&
           (command.cmdsize % 8u) == 0;
}

inline bool readDylibIdentity(const CommandTable& table, size_t offset, const load_command& command,
                              std::string_view& identity, uint32_t* currentVersion = nullptr) {
    if (command.cmdsize < sizeof(dylib_command))
        return false;
    dylib_command dylib{};
    if (!readStruct(table.bytes, offset, dylib))
        return false;
    const uint32_t nameOffset = dylib.dylib.name.offset;
    if (nameOffset >= command.cmdsize)
        return false;
    const size_t namePosition = offset + nameOffset;
    const size_t maximum = command.cmdsize - nameOffset;
    const char* name = reinterpret_cast<const char*>(table.bytes.data() + namePosition);
    const void* terminator = std::memchr(name, '\0', maximum);
    if (terminator == nullptr)
        return false;
    identity = std::string_view(name, static_cast<const char*>(terminator) - name);
    if (currentVersion != nullptr)
        *currentVersion = dylib.dylib.current_version;
    return true;
}

inline bool hasValidDylibIdentifier(std::span<const uint8_t> bytes) {
    const auto parsed = commandTable(bytes);
    if (!parsed.has_value()) return false;
    size_t cursor = parsed->begin;
    bool found = false;
    for (uint32_t index = 0; index < parsed->header.ncmds; ++index) {
        load_command command{};
        if (!readLoadCommand(*parsed, cursor, command)) return false;
        if (command.cmd == LC_ID_DYLIB) {
            std::string_view identity;
            if (!readDylibIdentity(*parsed, cursor, command, identity)) return false;
            found = true;
        }
        cursor += command.cmdsize;
    }
    return cursor == parsed->end && found;
}

inline std::optional<uint32_t> qtCoreCurrentVersion(std::span<const uint8_t> bytes) {
    const auto parsed = commandTable(bytes);
    if (!parsed.has_value())
        return std::nullopt;
    size_t cursor = parsed->begin;
    std::optional<uint32_t> version;
    for (uint32_t index = 0; index < parsed->header.ncmds; ++index) {
        load_command command{};
        if (!readLoadCommand(*parsed, cursor, command))
            return std::nullopt;
        if (command.cmd == LC_ID_DYLIB || command.cmd == LC_LOAD_DYLIB ||
            command.cmd == LC_LOAD_WEAK_DYLIB || command.cmd == LC_REEXPORT_DYLIB ||
            command.cmd == LC_LOAD_UPWARD_DYLIB) {
            std::string_view identity;
            uint32_t currentVersion = 0;
            if (!readDylibIdentity(*parsed, cursor, command, identity, &currentVersion))
                return std::nullopt;
            if (identity.find("QtCore") != std::string_view::npos ||
                identity.find("Qt6Core") != std::string_view::npos) {
                version = currentVersion;
            }
        }
        cursor += command.cmdsize;
    }
    if (cursor != parsed->end)
        return std::nullopt;
    return version;
}

inline bool isQCocoa(std::span<const uint8_t> bytes) {
    const auto parsed = commandTable(bytes);
    if (!parsed.has_value())
        return false;
    size_t cursor = parsed->begin;
    bool qcocoa = false;
    for (uint32_t index = 0; index < parsed->header.ncmds; ++index) {
        load_command command{};
        if (!readLoadCommand(*parsed, cursor, command))
            return false;
        if (command.cmd == LC_ID_DYLIB) {
            std::string_view identity;
            if (!readDylibIdentity(*parsed, cursor, command, identity))
                return false;
            const auto slash = identity.find_last_of('/');
            const auto name =
                slash == std::string_view::npos ? identity : identity.substr(slash + 1);
            qcocoa = name == "libqcocoa.dylib" || name == "qcocoa.dylib" || name == "qcocoa";
        }
        cursor += command.cmdsize;
    }
    return cursor == parsed->end && qcocoa;
}

} // namespace mosaic::mobile::macho_inspection
