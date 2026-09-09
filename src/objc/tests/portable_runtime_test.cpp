#include <mosaic/loader/MachOLoader.h>
#include <mosaic/objc/RuntimeBridge.h>
#include <mosaic/platform/Process.h>

#include <mach-o/loader.h>

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
constexpr uint64_t kBase = 0x100000000ULL;
constexpr size_t kImageSize = 0x1000;

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

void write32(std::span<uint8_t> bytes, size_t offset, uint32_t value) {
    std::memcpy(bytes.data() + offset, &value, sizeof(value));
}

void write64(std::span<uint8_t> bytes, size_t offset, uint64_t value) {
    std::memcpy(bytes.data() + offset, &value, sizeof(value));
}
std::vector<uint8_t> makeFixture() {
    std::vector<uint8_t> bytes(kImageSize, 0);
    auto* header = reinterpret_cast<mach_header_64*>(bytes.data());
    header->magic = MH_MAGIC_64;
    header->cputype = CPU_TYPE_ARM64;
    header->cpusubtype = 0;
    header->filetype = 0x8;  // MH_BUNDLE
    header->ncmds = 1;
    header->sizeofcmds = sizeof(segment_command_64) + 2 * sizeof(section_64);

    auto* segment = reinterpret_cast<segment_command_64*>(bytes.data() + sizeof(mach_header_64));
    segment->cmd = LC_SEGMENT_64;
    segment->cmdsize = sizeof(segment_command_64) + 2 * sizeof(section_64);
    std::memcpy(segment->segname, "__DATA", 6);
    segment->vmaddr = kBase;
    segment->vmsize = kImageSize;
    segment->fileoff = 0;
    segment->filesize = kImageSize;
    segment->maxprot = 3;
    segment->initprot = 3;
    segment->nsects = 2;

    auto* classList = reinterpret_cast<section_64*>(reinterpret_cast<uint8_t*>(segment) + sizeof(*segment));
    std::memcpy(classList->sectname, "__objc_classlist", 16);
    std::memcpy(classList->segname, "__DATA", 6);
    classList->addr = kBase + 0x400;
    classList->size = 8;
    classList->offset = 0x400;
    auto* selRefs = classList + 1;
    std::memcpy(selRefs->sectname, "__objc_selrefs", 14);
    std::memcpy(selRefs->segname, "__DATA", 6);
    selRefs->addr = kBase + 0x408;
    selRefs->size = 8;
    selRefs->offset = 0x408;

    constexpr size_t kClass = 0x500;
    constexpr size_t kMeta = 0x540;
    constexpr size_t kClassRO = 0x580;
    constexpr size_t kMetaRO = 0x5d0;
    constexpr size_t kMethods = 0x620;
    constexpr size_t kClassName = 0x700;
    constexpr size_t kSelectorName = 0x720;
    constexpr size_t kTypes = 0x730;
    constexpr size_t kImp = 0x800;

    write64(bytes, 0x400, kBase + kClass);
    write64(bytes, 0x408, kBase + kSelectorName);
    write64(bytes, kClass + 0, kBase + kMeta);
    write64(bytes, kClass + 8, 0xfeed0000ULL);
    write64(bytes, kClass + 32, kBase + kClassRO);
    write64(bytes, kMeta + 32, kBase + kMetaRO);
    write64(bytes, kClassRO + 24, kBase + kClassName);
    write64(bytes, kClassRO + 32, kBase + kMethods);
    write64(bytes, kMetaRO + 24, kBase + kClassName);

    write32(bytes, kMethods + 0, 24);
    write32(bytes, kMethods + 4, 1);
    write64(bytes, kMethods + 8, kBase + kSelectorName);
    write64(bytes, kMethods + 16, kBase + kTypes);
    write64(bytes, kMethods + 24, kBase + kImp);

    constexpr char className[] = "MosaicPortableObject";
    constexpr char selectorName[] = "answer";
    constexpr char types[] = "Q@:";
    std::memcpy(bytes.data() + kClassName, className, sizeof(className));
    std::memcpy(bytes.data() + kSelectorName, selectorName, sizeof(selectorName));
    std::memcpy(bytes.data() + kTypes, types, sizeof(types));
    constexpr uint32_t ret = 0xd65f03c0U;
    write32(bytes, kImp, ret);
    return bytes;
}

std::filesystem::path writeFixture(const std::vector<uint8_t>& bytes) {
    const auto path = std::filesystem::temp_directory_path() /
        ("mosaic-objc-portable-" + std::to_string(mosaic::platform::currentProcessId()) + ".bundle");
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    require(static_cast<bool>(out), "fixture can be written");
    return path;
}
}  // namespace

int main() try {
    const auto bytes = makeFixture();
    const auto path = writeFixture(bytes);
    std::error_code ignored;

    mosaic::loader::MappedImage image;
    const auto status = mosaic::loader::MachOLoader().materializeImage(path.string(), kBase, image);
    require(static_cast<bool>(status), status.message);

    mosaic::objc::ObjectiveCImageInfo info;
    auto objcStatus = mosaic::objc::prepareImage(image, info);
    require(static_cast<bool>(objcStatus), objcStatus.message);
    require(info.selectorsRegistered == 1, "portable runtime rewrites selector references");

    objcStatus = mosaic::objc::registerImage(image, info);
    require(static_cast<bool>(objcStatus), objcStatus.message);
    const auto cls = mosaic::objc::classAddress("MosaicPortableObject");
    require(cls.has_value() && *cls == kBase + 0x500, "portable runtime registers guest class identity");
    const auto selector = mosaic::objc::internSelector("answer");
    const auto method = mosaic::objc::resolveMethod(*cls, selector, false);
    require(method.has_value(), "portable runtime resolves guest instance method");
    require(method->implementation == kBase + 0x800, "method resolution preserves guest ARM64 IMP");
    require(method->typeEncoding == "Q@:", "method resolution preserves Objective-C ABI encoding");

    std::filesystem::remove(path, ignored);
    return 0;
} catch (const std::exception& exception) {
    std::cerr << exception.what() << '\n';
    return 1;
}
