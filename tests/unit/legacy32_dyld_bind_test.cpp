/*
 * Mosaic — classic ARM32 dyld bind contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <Dyld32Binder.h>

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <unistd.h>

using namespace mosaic::legacy32;

namespace {

uint32_t readWord(const GuestAddressSpace& memory, uint32_t address) {
    std::array<uint8_t, 4> bytes{};
    assert(memory.read(address, std::span<uint8_t>(bytes)));
    return static_cast<uint32_t>(bytes[0]) |
           (static_cast<uint32_t>(bytes[1]) << 8U) |
           (static_cast<uint32_t>(bytes[2]) << 16U) |
           (static_cast<uint32_t>(bytes[3]) << 24U);
}

void writeFile(const std::filesystem::path& path, std::span<const uint8_t> bytes) {
    std::ofstream stream(path, std::ios::binary);
    stream.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    assert(stream.good());
}

void appendCString(std::vector<uint8_t>& out, std::string_view value) {
    out.insert(out.end(), value.begin(), value.end());
    out.push_back(0U);
}

void appendULEB64(std::vector<uint8_t>& out, uint64_t value) {
    do {
        uint8_t byte = static_cast<uint8_t>(value & 0x7fU);
        value >>= 7U;
        if (value != 0) byte |= 0x80U;
        out.push_back(byte);
    } while (value != 0);
}

}  // namespace

int main() {
    constexpr int64_t slide = 0x10000;
    constexpr uint32_t dataPreferred = 0x1000U;
    constexpr uint32_t dataRuntime = dataPreferred + static_cast<uint32_t>(slide);

    std::vector<uint8_t> regular;
    regular.push_back(0x11U); // dylib ordinal 1
    regular.push_back(0x40U); // symbol
    appendCString(regular, "_foo");
    regular.push_back(0x51U); // pointer
    regular.push_back(0x70U); regular.push_back(0x00U); // seg0 + 0
    regular.push_back(0x60U); regular.push_back(0x04U); // addend +4
    regular.push_back(0x90U); // bind, offset becomes 4
    regular.push_back(0x3fU); // special ordinal -1 (main executable)
    regular.push_back(0x40U);
    appendCString(regular, "_bar");
    regular.push_back(0x60U); regular.push_back(0x7cU); // addend -4
    regular.push_back(0x90U);
    regular.push_back(0x00U);

    std::vector<uint8_t> weak;
    weak.push_back(0x41U); // weak-import symbol; ordinal is implicit -3
    appendCString(weak, "_weak");
    weak.push_back(0x51U);
    weak.push_back(0x70U); weak.push_back(0x08U);
    weak.push_back(0x90U);
    weak.push_back(0x41U);
    appendCString(weak, "_weak_back");
    weak.push_back(0x80U);
    appendULEB64(weak, std::numeric_limits<uint64_t>::max() - 11U); // ARM32 delta -12
    weak.push_back(0x90U);
    weak.push_back(0x00U);

    std::vector<uint8_t> lazy;
    lazy.push_back(0x11U);
    lazy.push_back(0x40U); appendCString(lazy, "_lazy1");
    lazy.push_back(0x70U); lazy.push_back(0x0cU);
    lazy.push_back(0x90U);
    lazy.push_back(0x00U); // separator; lazy parser must continue
    lazy.push_back(0x11U);
    lazy.push_back(0x40U); appendCString(lazy, "_lazy2");
    lazy.push_back(0x70U); lazy.push_back(0x10U);
    lazy.push_back(0x90U);
    lazy.push_back(0x00U);

    constexpr size_t regularOffset = 64U;
    constexpr size_t weakOffset = 160U;
    constexpr size_t lazyOffset = 224U;
    std::vector<uint8_t> fileBytes(384U, 0U);
    std::copy(regular.begin(), regular.end(), fileBytes.begin() + regularOffset);
    std::copy(weak.begin(), weak.end(), fileBytes.begin() + weakOffset);
    std::copy(lazy.begin(), lazy.end(), fileBytes.begin() + lazyOffset);

    const auto root = std::filesystem::temp_directory_path() /
        ("mosaic-dyld32-bind-" +
         std::to_string(static_cast<long long>(::getpid())));
    std::filesystem::create_directories(root);
    const auto path = root / "LegacyImage";
    writeFile(path, fileBytes);

    mosaic::loader::ImageInfo image;
    image.architecture = mosaic::loader::Architecture::Armv7;
    image.sliceOffset = 0U;
    image.sliceSize = fileBytes.size();
    image.dependencies = {"/usr/lib/libA.dylib"};

    mosaic::loader::SegmentInfo data;
    data.name = "__DATA";
    data.virtualAddress = dataPreferred;
    data.virtualSize = GuestAddressSpace::kPageSize;
    data.initialProtection = 0x03;
    image.segments.push_back(data);

    mosaic::loader::DyldInfo dyld;
    dyld.bind.fileOffset = regularOffset;
    dyld.bind.size = regular.size();
    dyld.weakBind.fileOffset = weakOffset;
    dyld.weakBind.size = weak.size();
    dyld.lazyBind.fileOffset = lazyOffset;
    dyld.lazyBind.size = lazy.size();
    image.dyldInfo = dyld;

    GuestAddressSpace memory;
    assert(memory.map(dataRuntime, GuestAddressSpace::kPageSize,
                      MemoryAccess::Read | MemoryAccess::Write));

    struct Seen {
        std::string symbol;
        int32_t ordinal = 0;
        bool weak = false;
    };
    std::vector<Seen> seen;

    const Dyld32SymbolResolver resolver = [&](const Dyld32BindRequest& request,
                                               uint32_t& address) -> mosaic::core::Status {
        seen.push_back({std::string(request.symbolName), request.libraryOrdinal,
                        request.weakImport});
        if (request.symbolName == "_foo") address = 0x20000U;
        else if (request.symbolName == "_bar") address = 0x30000U;
        else if (request.symbolName == "_weak" || request.symbolName == "_weak_back") address = 0U;
        else if (request.symbolName == "_lazy1") address = 0x40000U;
        else if (request.symbolName == "_lazy2") address = 0x50000U;
        else return mosaic::core::Status::error(
            mosaic::core::StatusCode::NotFound, "unexpected bind symbol");
        return mosaic::core::Status::ok();
    };

    Dyld32BindReport report;
    assert(Dyld32Binder::apply(path.string(), image, memory, slide,
                               Dyld32BindStream::Regular, resolver, &report));
    assert(report.bindOperations == 2U);
    assert(report.symbolsResolved == 2U);
    assert(readWord(memory, dataRuntime + 0U) == 0x20004U);
    assert(readWord(memory, dataRuntime + 4U) == 0x2fffcU);
    assert(seen.size() == 2U);
    assert(seen[0].symbol == "_foo" && seen[0].ordinal == 1 && !seen[0].weak);
    assert(seen[1].symbol == "_bar" && seen[1].ordinal == -1 && !seen[1].weak);

    report = {};
    assert(Dyld32Binder::apply(path.string(), image, memory, slide,
                               Dyld32BindStream::Weak, resolver, &report));
    assert(report.bindOperations == 2U);
    assert(readWord(memory, dataRuntime + 8U) == 0U);
    assert(readWord(memory, dataRuntime + 0U) == 0U);
    assert(seen[seen.size() - 2U].symbol == "_weak");
    assert(seen.back().symbol == "_weak_back");
    assert(seen.back().ordinal == -3);
    assert(seen.back().weak);

    report = {};
    assert(Dyld32Binder::apply(path.string(), image, memory, slide,
                               Dyld32BindStream::Lazy, resolver, &report));
    assert(report.bindOperations == 2U);
    assert(readWord(memory, dataRuntime + 12U) == 0x40000U);
    assert(readWord(memory, dataRuntime + 16U) == 0x50000U);
    assert(seen[seen.size() - 2U].symbol == "_lazy1");
    assert(seen[seen.size() - 1U].symbol == "_lazy2");

    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    return 0;
}
