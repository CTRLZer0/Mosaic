#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <unistd.h>

#include <mosaic/core/Status.h>
#include <mosaic/loader/CodeSignature.h>
#if defined(__APPLE__)
#include <mosaic/loader/AppleProtectedImageMaterializer.h>
#include <sys/mman.h>
#endif
#include <mosaic/loader/MachOLoader.h>
#include <mosaic/loader/ProtectedImageMaterializerRegistry.h>
#include <mosaic/loader/MachODependencyGraph.h>
#include <mosaic/loader/MappedImage.h>

#include "TestSupport.h"

namespace {

class TemporaryFile {
public:
    explicit TemporaryFile(std::span<const uint8_t> contents) {
        static unsigned int ordinal = 0;
        path_ = std::filesystem::temp_directory_path() /
                ("mosaic-loader-test-" + std::to_string(getpid()) + "-" +
                 std::to_string(ordinal++) + ".bin");
        std::ofstream output(path_, std::ios::binary | std::ios::trunc);
        output.write(reinterpret_cast<const char*>(contents.data()),
                     static_cast<std::streamsize>(contents.size()));
    }

    explicit TemporaryFile(std::string_view contents)
        : TemporaryFile(std::span(reinterpret_cast<const uint8_t*>(contents.data()),
                                  contents.size())) {}

    ~TemporaryFile() {
        std::error_code ignored;
        std::filesystem::remove(path_, ignored);
    }

    const std::filesystem::path& path() const { return path_; }

private:
    std::filesystem::path path_;
};

std::vector<uint8_t> readFile(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    require(static_cast<bool>(input), "test can read its own executable");
    const auto size = input.tellg();
    require(size >= 0, "test executable size is available");
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    input.seekg(0);
    require(bytes.empty() || static_cast<bool>(input.read(reinterpret_cast<char*>(bytes.data()), size)),
            "test can read its complete executable");
    return bytes;
}

void appendBig32(std::vector<uint8_t>& bytes, uint32_t value) {
    bytes.push_back(static_cast<uint8_t>(value >> 24U));
    bytes.push_back(static_cast<uint8_t>(value >> 16U));
    bytes.push_back(static_cast<uint8_t>(value >> 8U));
    bytes.push_back(static_cast<uint8_t>(value));
}

void appendLittle32(std::vector<uint8_t>& bytes, uint32_t value) {
    bytes.push_back(static_cast<uint8_t>(value));
    bytes.push_back(static_cast<uint8_t>(value >> 8U));
    bytes.push_back(static_cast<uint8_t>(value >> 16U));
    bytes.push_back(static_cast<uint8_t>(value >> 24U));
}

void appendLittle64(std::vector<uint8_t>& bytes, uint64_t value) {
    appendLittle32(bytes, static_cast<uint32_t>(value));
    appendLittle32(bytes, static_cast<uint32_t>(value >> 32U));
}

#if defined(__APPLE__)
size_t gProtectedRemapCalls = 0;
size_t gProtectedRemapLength = 0;
uint32_t gProtectedRemapCryptId = 0;
uint32_t gProtectedRemapCpuType = 0;
uint32_t gProtectedRemapCpuSubtype = 0;

int testProtectedRemap(void* address, size_t length, uint32_t cryptId,
                       int cpuType, int cpuSubtype) {
    ++gProtectedRemapCalls;
    gProtectedRemapLength = length;
    gProtectedRemapCryptId = cryptId;
    gProtectedRemapCpuType = static_cast<uint32_t>(cpuType);
    gProtectedRemapCpuSubtype = static_cast<uint32_t>(cpuSubtype);
    if (::mprotect(address, length, PROT_READ | PROT_WRITE) != 0) return -1;
    std::fill_n(static_cast<uint8_t*>(address), length, 0x6c);
    return 0;
}
#endif

class UnsupportedProtectedMaterializer final
    : public mosaic::loader::ProtectedImageMaterializer {
public:
    mosaic::core::Status materializeEncryptedRange(
        std::string_view, const mosaic::loader::ImageInfo&, uint64_t,
        std::span<const uint8_t>, std::span<uint8_t>) const override {
        ++calls;
        return mosaic::core::Status::error(
            mosaic::core::StatusCode::Unsupported,
            "test provider does not support image");
    }

    mutable size_t calls = 0;
};

class TestProtectedMaterializer final : public mosaic::loader::ProtectedImageMaterializer {
public:
    mosaic::core::Status materializeEncryptedRange(
        std::string_view, const mosaic::loader::ImageInfo&, uint64_t fileOffset,
        std::span<const uint8_t> protectedBytes,
        std::span<uint8_t> destination) const override {
        ++calls;
        observedOffset = fileOffset;
        observedProtectedBytes.assign(protectedBytes.begin(), protectedBytes.end());
        std::fill(destination.begin(), destination.end(), 0x5a);
        return mosaic::core::Status::ok();
    }

    mutable size_t calls = 0;
    mutable uint64_t observedOffset = 0;
    mutable std::vector<uint8_t> observedProtectedBytes;
};

}  // namespace

int main(int argc, char** argv) try {
    require(argc > 0, "test executable path is available");

    mosaic::loader::MachOLoader loader;
    mosaic::loader::ImageInspectionStats inspection;
    auto status = mosaic::core::Status::ok();

#if defined(__APPLE__)
    mosaic::loader::ImageInfo image;
    status = loader.inspectImage(argv[0], image, inspection);
    require(static_cast<bool>(status), status.message);
    require(image.type == mosaic::loader::ImageType::Executable,
            "test executable is recognized as MH_EXECUTE");
    require(!image.segments.empty(), "test executable exposes at least one segment");
    require(image.entryPointOffset.has_value(), "test executable exposes LC_MAIN");
    require(image.sliceSize > 0, "selected Mach-O slice has a size");
    require(inspection.bytesRead < inspection.fileBytes,
            "inspection avoids reading executable code and resource payloads");

    status = loader.loadImage(argv[0]);
    require(static_cast<bool>(status), status.message);
    require(loader.images().size() == 1, "loadImage records a validated image");

    mosaic::loader::MappedImage mapped;
    status = loader.materializeImage(argv[0], 0, mapped);
    require(static_cast<bool>(status), status.message);
    require(!mapped.bytes().empty(), "materialized image owns guest memory");
    require(mapped.loadAddress() == mapped.preferredBaseAddress(),
            "default materialization preserves preferred addresses");
    require(mapped.slide() == 0, "default materialization has no slide");
    require(mapped.entryPointAddress().has_value(),
            "materialized executable resolves its runtime entry point");
    const auto text = std::find_if(image.segments.begin(), image.segments.end(),
                                   [](const auto& segment) { return segment.name == "__TEXT"; });
    require(text != image.segments.end(), "test executable contains __TEXT");
    const auto textOffset = mapped.offsetForVMAddress(text->virtualAddress, text->fileSize);
    require(textOffset.has_value(), "__TEXT preferred address maps to guest memory");
    require(mapped.bytes()[*textOffset] == 0xcf && mapped.bytes()[*textOffset + 1] == 0xfa,
            "materialized __TEXT starts with the Mach-O magic");

    mosaic::loader::MappedImage slid;
    constexpr uint64_t kTestSlide = 0x4000;
    status = loader.materializeImage(argv[0], mapped.preferredBaseAddress() + kTestSlide, slid);
    require(static_cast<bool>(status), status.message);
    require(slid.slide() == kTestSlide, "explicit load address applies a deterministic slide");
    require(*slid.entryPointAddress() == *mapped.entryPointAddress() + kTestSlide,
            "runtime entry point follows the image slide");

    const auto executable = readFile(argv[0]);
    require(image.sliceOffset + image.sliceSize <= executable.size(),
            "selected test executable slice is within its file");
    require(image.codeSignature.has_value(), "test executable has an embedded code signature");
    mosaic::loader::CodeSignatureVerifier signatureVerifier;
    mosaic::loader::CodeSignatureInfo signature;
    status = signatureVerifier.verify(argv[0], image, signature);
    require(static_cast<bool>(status), status.message);
    require(signature.present && signature.codeSlotsValid,
            "embedded CodeDirectory authenticates every code page");
    require(!signature.codeDirectories.empty(), "at least one SHA-256 CodeDirectory is available");
    require(signature.codeDirectories.front().cdHash.size() == 40,
            "CodeDirectory exposes the canonical 20-byte cdhash");

    auto tamperedBytes = executable;
    require(image.codeSignature->fileOffset > 64, "signed code range contains test bytes");
    const size_t tamperOffset = static_cast<size_t>(image.sliceOffset + 64);
    tamperedBytes[tamperOffset] ^= 0x01;
    TemporaryFile tamperedFile(tamperedBytes);
    mosaic::loader::CodeSignatureInfo tamperedSignature;
    status = signatureVerifier.verify(tamperedFile.path().string(), image, tamperedSignature);
    require(status.code == mosaic::core::StatusCode::IntegrityFailure,
            "altering a signed page is detected as an integrity failure");

    std::vector<uint8_t> universal;
    appendBig32(universal, 0xcafebabe);  // FAT_MAGIC
    appendBig32(universal, 1);           // nfat_arch
    appendBig32(universal, 0x0100000c);  // CPU_TYPE_ARM64
    appendBig32(universal, image.architecture == mosaic::loader::Architecture::Arm64e ? 2 : 0);
    appendBig32(universal, 28);  // slice offset after fat_header + fat_arch
    appendBig32(universal, static_cast<uint32_t>(image.sliceSize));
    appendBig32(universal, 0);  // alignment
    universal.insert(universal.end(), executable.begin() + image.sliceOffset,
                     executable.begin() + image.sliceOffset + image.sliceSize);
    TemporaryFile universalFile(universal);
    mosaic::loader::ImageInfo universalImage;
    status = loader.inspectImage(universalFile.path().string(), universalImage);
    require(static_cast<bool>(status), status.message);
    require(universalImage.sliceOffset == 28, "FAT loader selects the ARM64 slice");
    require(universalImage.type == mosaic::loader::ImageType::Executable,
            "selected FAT slice is parsed as an executable");
    mosaic::loader::MappedImage universalMapping;
    status = loader.materializeImage(universalFile.path().string(), 0, universalMapping);
    require(static_cast<bool>(status), status.message);
    require(universalMapping.bytes().size() == mapped.bytes().size() &&
            universalMapping.entryPointAddress() == mapped.entryPointAddress() &&
            universalMapping.info().exports.size() == image.exports.size(),
            "bounded inspection and full materialization agree for FAT input");
    mosaic::loader::CodeSignatureInfo universalSignature;
    status = signatureVerifier.verify(universalFile.path().string(), universalImage,
                                      universalSignature);
    require(static_cast<bool>(status), status.message);
    require(universalSignature.codeSlotsValid,
            "CodeDirectory verification uses offsets relative to a FAT slice");

    if (argc >= 2) {
        mosaic::loader::ImageInfo dylib;
        status = loader.inspectImage(argv[1], dylib);
        require(static_cast<bool>(status), status.message);
        require(dylib.type == mosaic::loader::ImageType::DynamicLibrary,
                "guest library is recognized as MH_DYLIB");
        require(!dylib.installName.empty(), "guest library exposes LC_ID_DYLIB");
        require(!dylib.runPaths.empty(), "guest library exposes LC_RPATH entries");
        require(dylib.exportsTrie.has_value(), "guest library exposes an export trie");
        const auto exported =
            std::find_if(dylib.exports.begin(), dylib.exports.end(), [](const auto& symbol) {
                return symbol.name == "_mosaic_guest_add";
            });
        require(exported != dylib.exports.end() && !exported->isReexport(),
                "export trie resolves the guest function");
        require(exported->imageOffset != 0,
                "regular guest export has a non-zero image offset");
    }
    if (argc >= 3) {
        mosaic::loader::ImageInfo facade;
        status = loader.inspectImage(argv[2], facade);
        require(static_cast<bool>(status), status.message);
        require(facade.reexportedDependencyIndexes.size() == 1,
                "LC_REEXPORT_DYLIB is preserved in dependency metadata");
        const size_t reexportIndex = facade.reexportedDependencyIndexes.front();
        require(reexportIndex < facade.dependencies.size() &&
                    facade.dependencies[reexportIndex].find("MosaicGuestBase") !=
                        std::string::npos,
                "facade re-exports the expected guest base library");
    }
    if (argc >= 4) {
        mosaic::loader::ImageInfo weakExecutable;
        status = loader.inspectImage(argv[3], weakExecutable);
        require(static_cast<bool>(status), status.message);
        require(weakExecutable.weakDependencyIndexes.size() == 1,
                "LC_LOAD_WEAK_DYLIB is preserved in dependency metadata");
        const size_t weakIndex = weakExecutable.weakDependencyIndexes.front();
        require(weakIndex < weakExecutable.dependencies.size() &&
                    weakExecutable.dependencies[weakIndex].find("MosaicHelloOptional") !=
                        std::string::npos,
                "weak dependency metadata references the optional guest library");
    }

#endif

    // x86-64 slices must be recognized (not rejected) so callers can report
    // the binary's real architecture, even though the host cannot execute it.
    {
        std::vector<uint8_t> thinX86;
        appendLittle32(thinX86, 0xfeedfacf);  // MH_MAGIC_64 (little-endian)
        appendLittle32(thinX86, 0x01000007);  // CPU_TYPE_X86_64
        appendLittle32(thinX86, 3);           // CPU_SUBTYPE_X86_64_ALL
        appendLittle32(thinX86, 2);           // filetype MH_EXECUTE
        appendLittle32(thinX86, 0);           // ncmds
        appendLittle32(thinX86, 0);           // sizeofcmds
        appendLittle32(thinX86, 0);           // flags
        appendLittle32(thinX86, 0);           // reserved
        TemporaryFile x86File(thinX86);
        mosaic::loader::ImageInfo x86Image;
        status = loader.inspectImage(x86File.path().string(), x86Image);
        require(static_cast<bool>(status), status.message);
        require(x86Image.architecture == mosaic::loader::Architecture::X86_64,
                "thin x86-64 image is recognized as X86_64");
    }

    // ARM64e must remain inspectable on hosts that cannot execute PAC code.
    {
        std::vector<uint8_t> thinArm64e;
        appendLittle32(thinArm64e, 0xfeedfacf);
        appendLittle32(thinArm64e, 0x0100000c);  // CPU_TYPE_ARM64
        appendLittle32(thinArm64e, 2);           // CPU_SUBTYPE_ARM64E
        appendLittle32(thinArm64e, 2);           // MH_EXECUTE
        appendLittle32(thinArm64e, 0);
        appendLittle32(thinArm64e, 0);
        appendLittle32(thinArm64e, 0);
        appendLittle32(thinArm64e, 0);
        TemporaryFile arm64eFile(thinArm64e);
        mosaic::loader::ImageInfo arm64eImage;
        status = loader.inspectImage(arm64eFile.path().string(), arm64eImage);
        require(static_cast<bool>(status), status.message);
        require(arm64eImage.architecture == mosaic::loader::Architecture::Arm64e,
                "thin arm64e image is recognized independently of host ISA");
    }

    // FairPlay-style encrypted ranges are metadata, never executable bytes.
    {
        constexpr uint64_t kVmAddress = 0x100000000ULL;
        constexpr uint32_t kFileSize = 256;
        constexpr uint32_t kCryptOffset = 128;
        constexpr uint32_t kCryptSize = 16;
        std::vector<uint8_t> encrypted;
        for (auto value : {0xfeedfacfU, 0x0100000cU, 0U, 2U, 2U, 96U, 0U, 0U})
            appendLittle32(encrypted, value);
        appendLittle32(encrypted, 0x19); // LC_SEGMENT_64
        appendLittle32(encrypted, 72);
        encrypted.resize(encrypted.size() + 16, 0); // segname
        appendLittle64(encrypted, kVmAddress);
        appendLittle64(encrypted, kFileSize);
        appendLittle64(encrypted, 0);
        appendLittle64(encrypted, kFileSize);
        for (auto value : {5U, 5U, 0U, 0U}) appendLittle32(encrypted, value);
        appendLittle32(encrypted, 0x2c); // LC_ENCRYPTION_INFO_64
        appendLittle32(encrypted, 24);
        appendLittle32(encrypted, kCryptOffset);
        appendLittle32(encrypted, kCryptSize);
        appendLittle32(encrypted, 1); // cryptid
        appendLittle32(encrypted, 0); // pad
        encrypted.resize(kFileSize, 0x11);
        std::fill(encrypted.begin() + kCryptOffset,
                  encrypted.begin() + kCryptOffset + kCryptSize, 0xa5);

        TemporaryFile encryptedFile(encrypted);
        mosaic::loader::ImageInfo encryptedInfo;
        status = loader.inspectImage(encryptedFile.path().string(), encryptedInfo);
        require(static_cast<bool>(status), status.message);
        require(encryptedInfo.isEncrypted() && encryptedInfo.encryption.has_value(),
                "LC_ENCRYPTION_INFO_64 is exposed as protected image metadata");
        require(encryptedInfo.cpuType == 0x0100000cU && encryptedInfo.cpuSubtype == 0U,
                "Mach-O CPU metadata is preserved for protected image providers");
        require(encryptedInfo.encryption->fileOffset == kCryptOffset &&
                    encryptedInfo.encryption->size == kCryptSize &&
                    encryptedInfo.encryption->cryptId == 1,
                "encrypted range preserves cryptoff, cryptsize and cryptid");

        mosaic::loader::MappedImage rejected;
        status = loader.materializeImage(encryptedFile.path().string(), 0, rejected);
        require(status.code == mosaic::core::StatusCode::Unsupported,
                "raw materialization refuses encrypted executable bytes");

        TestProtectedMaterializer materializer;
        mosaic::loader::MappedImage materialized;
        status = loader.materializeImage(
            encryptedFile.path().string(), 0, materialized, &materializer);
        require(static_cast<bool>(status), status.message);
        require(materializer.calls == 1 && materializer.observedOffset == kCryptOffset &&
                    materializer.observedProtectedBytes ==
                        std::vector<uint8_t>(kCryptSize, 0xa5),
                "protected materializer receives the original encrypted range exactly once");
        const auto mappedCryptOffset = materialized.offsetForFileOffset(kCryptOffset, kCryptSize);
        require(mappedCryptOffset.has_value(), "encrypted file range maps into guest memory");
        require(std::all_of(materialized.bytes().begin() + *mappedCryptOffset,
                            materialized.bytes().begin() + *mappedCryptOffset + kCryptSize,
                            [](uint8_t byte) { return byte == 0x5a; }),
                "protected materializer output replaces ciphertext only in guest memory");

        auto unsupported = std::make_shared<UnsupportedProtectedMaterializer>();
        auto fallback = std::make_shared<TestProtectedMaterializer>();
        mosaic::loader::ProtectedImageMaterializerRegistry registry;
        registry.add(unsupported);
        registry.add(fallback);
        mosaic::loader::MappedImage fallbackImage;
        status = loader.materializeImage(
            encryptedFile.path().string(), 0, fallbackImage, &registry);
        require(static_cast<bool>(status), status.message);
        require(unsupported->calls == 1 && fallback->calls == 1,
                "protected materializer registry falls through unsupported providers");
    }

#if defined(__APPLE__)
    // Apple FairPlay mappings may require a host-page-aligned superset of the
    // guest-visible encrypted range. Preserve the exact ARM64e CPU subtype.
    {
        const long pageSizeRaw = ::sysconf(_SC_PAGESIZE);
        require(pageSizeRaw > 0, "host page size is available");
        const uint32_t pageSize = static_cast<uint32_t>(pageSizeRaw);
        const uint32_t cryptOffset = pageSize + pageSize / 4;
        const uint32_t cryptSize = pageSize / 2;
        const uint32_t fileSize = pageSize * 2;

        std::vector<uint8_t> protectedImage;
        for (auto value : {0xfeedfacfU, 0x0100000cU, 0x80000002U, 2U, 2U, 96U, 0U, 0U})
            appendLittle32(protectedImage, value);
        appendLittle32(protectedImage, 0x19);
        appendLittle32(protectedImage, 72);
        protectedImage.resize(protectedImage.size() + 16, 0);
        appendLittle64(protectedImage, 0x100000000ULL);
        appendLittle64(protectedImage, fileSize);
        appendLittle64(protectedImage, 0);
        appendLittle64(protectedImage, fileSize);
        for (auto value : {5U, 5U, 0U, 0U}) appendLittle32(protectedImage, value);
        appendLittle32(protectedImage, 0x2c);
        appendLittle32(protectedImage, 24);
        appendLittle32(protectedImage, cryptOffset);
        appendLittle32(protectedImage, cryptSize);
        appendLittle32(protectedImage, 1);
        appendLittle32(protectedImage, 0);
        protectedImage.resize(fileSize, 0xa5);

        TemporaryFile file(protectedImage);
        mosaic::loader::ImageInfo info;
        status = loader.inspectImage(file.path().string(), info);
        require(static_cast<bool>(status), status.message);
        require(info.architecture == mosaic::loader::Architecture::Arm64e &&
                    info.cpuSubtype == 0x80000002U,
                "protected provider receives original ARM64e subtype capabilities");

        gProtectedRemapCalls = 0;
        mosaic::loader::AppleProtectedImageMaterializer appleMaterializer(&testProtectedRemap);
        mosaic::loader::MappedImage imageWithPlaintext;
        status = loader.materializeImage(
            file.path().string(), 0, imageWithPlaintext, &appleMaterializer);
        require(static_cast<bool>(status), status.message);
        require(gProtectedRemapCalls == 1 && gProtectedRemapLength == pageSize &&
                    gProtectedRemapCryptId == 1 &&
                    gProtectedRemapCpuType == 0x0100000cU &&
                    gProtectedRemapCpuSubtype == 0x80000002U,
                "Apple provider uses aligned remap and original CPU metadata");
        const auto offset = imageWithPlaintext.offsetForFileOffset(cryptOffset, cryptSize);
        require(offset.has_value(), "protected plaintext range maps into guest memory");
        require(std::all_of(imageWithPlaintext.bytes().begin() + *offset,
                            imageWithPlaintext.bytes().begin() + *offset + cryptSize,
                            [](uint8_t byte) { return byte == 0x6c; }),
                "Apple provider copies only plaintext window into guest memory");
    }
#endif

    // A universal binary containing only an x86-64 slice is recognized too.
    {
        std::vector<uint8_t> thinX86;
        appendLittle32(thinX86, 0xfeedfacf);
        appendLittle32(thinX86, 0x01000007);
        appendLittle32(thinX86, 3);
        appendLittle32(thinX86, 2);
        appendLittle32(thinX86, 0);
        appendLittle32(thinX86, 0);
        appendLittle32(thinX86, 0);
        appendLittle32(thinX86, 0);
        std::vector<uint8_t> universal;
        appendBig32(universal, 0xcafebabe);  // FAT_MAGIC
        appendBig32(universal, 1);           // nfat_arch
        appendBig32(universal, 0x01000007);  // CPU_TYPE_X86_64
        appendBig32(universal, 3);           // CPU_SUBTYPE_X86_64_ALL
        appendBig32(universal, 28);
        appendBig32(universal, static_cast<uint32_t>(thinX86.size()));
        appendBig32(universal, 0);
        universal.insert(universal.end(), thinX86.begin(), thinX86.end());
        TemporaryFile universalFile(universal);
        mosaic::loader::ImageInfo x86Image;
        status = loader.inspectImage(universalFile.path().string(), x86Image);
        require(static_cast<bool>(status), status.message);
        require(x86Image.architecture == mosaic::loader::Architecture::X86_64,
                "universal x86-64-only image is recognized as X86_64");
    }

    // A large sparse payload with a distant export trie exercises bounded I/O
    // without allocating/copying a large fixture or depending on timing.
    {
        constexpr uint32_t sliceSize = 128 * 1024 * 1024;
        std::vector<uint8_t> header;
        for (auto value : {0xfeedfacfU, 0x0100000cU, 0U, 6U, 2U, 88U, 0U, 0U})
            appendLittle32(header, value);
        appendLittle32(header, 0x19); // LC_SEGMENT_64
        appendLittle32(header, 72);
        header.resize(56, 0); // segment name
        for (auto value : {0U, 0U, sliceSize, 0U, 0U, 0U, sliceSize, 0U, 5U, 5U, 0U, 0U})
            appendLittle32(header, value);
        const std::vector<uint8_t> trie{0, 1, '_', 'x', 0, 6, 2, 0, 1, 0};
        appendLittle32(header, 0x80000033); // LC_DYLD_EXPORTS_TRIE
        appendLittle32(header, 16);
        appendLittle32(header, sliceSize - static_cast<uint32_t>(trie.size()));
        appendLittle32(header, static_cast<uint32_t>(trie.size()));
        TemporaryFile sparse(header);
        {
            std::fstream file(sparse.path(), std::ios::binary | std::ios::in | std::ios::out);
            file.seekp(sliceSize - trie.size());
            file.write(reinterpret_cast<const char*>(trie.data()), trie.size());
        }
        mosaic::loader::ImageInfo sparseImage;
        status = loader.inspectImage(sparse.path().string(), sparseImage, inspection);
        require(static_cast<bool>(status), status.message);
        require(inspection.fileBytes == sliceSize && inspection.bytesRead < 1024,
                "128 MiB image inspection reads less than one KiB");
        require(sparseImage.exports.size() == 1 && sparseImage.exports[0].name == "_x" &&
                sparseImage.exports[0].imageOffset == 1,
                "bounded inspection still parses the distant export trie");
        require(sparseImage.segments[0].fileSize == sliceSize,
                "segment bounds use full slice size, not header buffer size");

        // FAT64 selection uses full file bounds despite only loading the table.
        std::vector<uint8_t> fat;
        for (auto value : {0xcafebabfU, 1U, 0x0100000cU, 0U, 0U, 4096U,
                           0U, sliceSize, 12U, 0U}) appendBig32(fat, value);
        TemporaryFile fatFile(fat);
        {
            std::fstream file(fatFile.path(), std::ios::binary | std::ios::in | std::ios::out);
            file.seekp(4096);
            file.write(reinterpret_cast<const char*>(header.data()), header.size());
            file.seekp(4096ULL + sliceSize - trie.size());
            file.write(reinterpret_cast<const char*>(trie.data()), trie.size());
        }
        status = loader.inspectImage(fatFile.path().string(), sparseImage, inspection);
        require(static_cast<bool>(status), status.message);
        require(sparseImage.sliceOffset == 4096 && sparseImage.exports.size() == 1 &&
                inspection.bytesRead < 1024, "FAT64 retains slice-relative export offsets");
        std::filesystem::resize_file(fatFile.path(), 4096 + sliceSize - 1);
        status = loader.inspectImage(fatFile.path().string(), sparseImage);
        require(status.code == mosaic::core::StatusCode::InvalidFormat,
                "a FAT64 slice beyond physical file bounds is rejected");
        std::filesystem::resize_file(sparse.path(), header.size());
        status = loader.inspectImage(sparse.path().string(), sparseImage);
        require(status.code == mosaic::core::StatusCode::InvalidFormat,
                "thin segment beyond physical file bounds is rejected");
    }

    // Many root edges force node-vector growth while the importer is in use.
    {
        std::vector<uint8_t> leafHeader;
        for (auto value : {0xfeedfacfU, 0x0100000cU, 0U, 6U, 0U, 0U, 0U, 0U})
            appendLittle32(leafHeader, value);
        std::vector<std::unique_ptr<TemporaryFile>> leaves;
        std::vector<uint8_t> commands;
        const auto dependency = [&](uint32_t kind, const std::string& name) {
            const uint32_t size = static_cast<uint32_t>((24 + name.size() + 1 + 7) & ~size_t{7});
            const auto start = commands.size();
            for (auto value : {kind, size, 24U, 0U, 0U, 0U}) appendLittle32(commands, value);
            commands.insert(commands.end(), name.begin(), name.end());
            commands.resize(start + size, 0);
        };
        for (int index = 0; index < 24; ++index) {
            leaves.push_back(std::make_unique<TemporaryFile>(leafHeader));
            dependency(0xc, leaves.back()->path().string());
        }
        dependency(0x8000001f, leaves.front()->path().string()); // reused re-export
        dependency(0x80000018, leaves.front()->path().string() + ".missing"); // weak
        dependency(0xc, "/System/Library/MosaicMissingTest.framework/MosaicMissingTest");
        std::vector<uint8_t> rootHeader;
        for (auto value : {0xfeedfacfU, 0x0100000cU, 0U, 2U, 27U,
                           static_cast<uint32_t>(commands.size()), 0U, 0U})
            appendLittle32(rootHeader, value);
        rootHeader.insert(rootHeader.end(), commands.begin(), commands.end());
        TemporaryFile root(rootHeader);
        mosaic::loader::MachODependencyGraphResult graph;
        mosaic::loader::MachODependencyResolver resolver({root.path().string(), {}, true});
        status = mosaic::loader::MachODependencyGraph().build(root.path().string(), resolver, graph);
        require(static_cast<bool>(status), status.message);
        require(graph.nodes.size() == 25 && graph.edges.size() == 27 &&
                graph.report.reusedNodes == 1 && graph.report.unresolvedWeakEdges == 1 &&
                graph.report.externalSystemEdges == 1 && graph.report.unresolvedRequiredEdges == 0,
                "graph expansion preserves reused, weak and external edges across reallocations");
        require(graph.edges[24].kind == mosaic::loader::MachODependencyEdgeKind::Reexport &&
                graph.edges[24].targetIndex == graph.edges[0].targetIndex,
                "re-export edge retains its canonical target");
    }

    mosaic::loader::ImageInfo missing;
    status = loader.inspectImage("/definitely/missing/Mosaic.app/Mosaic", missing);
    require(status.code == mosaic::core::StatusCode::NotFound,
            "missing image reports NotFound");

    TemporaryFile truncated("MZ");
    mosaic::loader::ImageInfo malformed;
    status = loader.inspectImage(truncated.path().string(), malformed);
    require(status.code == mosaic::core::StatusCode::InvalidFormat,
            "truncated image reports InvalidFormat");

    std::cout << "Mach-O loader tests passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "Mach-O loader test failed: " << error.what() << '\n';
    return 1;
}
