// mosaic-aot: build native AOT artifacts for Mosaic guests.
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include <mosaic/aot/AOTImage.h>

#if defined(MOSAIC_AOT_LEGACY32)
#include <AOT32Carrier.h>
#include <AOT32Compiler.h>
#include <AOT32Image.h>
#include <mosaic/loader/MachO32Inspector.h>
#include <mosaic/loader/MachOLoader.h>
#endif

using namespace mosaic;

int main(int argc, char** argv) {
    std::string carrierPath;
    int argument = 1;
    if (argc >= 3 && std::string_view(argv[1]) == "--carrier") {
        carrierPath = argv[2];
        argument = 3;
    }
    if (argc - argument != 2) {
        std::cerr << "Usage: mosaic-aot [--carrier <arm64-carrier.dylib>] <guest-executable> <output>\n"
                     "Builds an ARM64 AOT image or an ARM32->AArch64 .mo32 artifact.\n";
        return 64;
    }
    const char* inputPath = argv[argument];
    const char* outputPath = argv[argument + 1];

#if defined(MOSAIC_AOT_LEGACY32)
    loader::ImageInfo legacyImage;
    const auto legacyInspection = loader::MachO32Inspector().inspectImage(inputPath, legacyImage);
    if (legacyInspection && loader::is32BitArchitecture(legacyImage.architecture)) {
        legacy32::AOT32CompileConfig config;
        legacy32::AOT32CompileReport report;
        const auto status = legacy32::AOT32Compiler::compileExecutableToFile(
            inputPath, outputPath, config, &report);
        if (!status) {
            std::cerr << "mosaic-aot: ARM32 compilation failed: " << status.message << '\n';
            return 1;
        }
        if (!carrierPath.empty()) {
            legacy32::AOT32Artifact artifact;
            auto carrierStatus = legacy32::AOT32Image::read(outputPath, artifact);
            if (!carrierStatus) {
                std::cerr << "mosaic-aot: unable to reload AOT32 artifact: "
                          << carrierStatus.message << '\n';
                return 1;
            }
            std::vector<uint8_t> carrier;
            legacy32::AOT32CarrierLayout layout;
            carrierStatus = legacy32::AOT32Carrier::build(artifact.code, carrier, &layout);
            if (!carrierStatus) {
                std::cerr << "mosaic-aot: ARM64 carrier build failed: "
                          << carrierStatus.message << '\n';
                return 1;
            }
            std::ofstream stream(carrierPath, std::ios::binary | std::ios::trunc);
            if (!stream || !stream.write(reinterpret_cast<const char*>(carrier.data()),
                                          static_cast<std::streamsize>(carrier.size()))) {
                std::cerr << "mosaic-aot: unable to write ARM64 carrier\n";
                return 1;
            }
            std::cout << "ARM64 carrier:   " << carrierPath << " (code @ 0x" << std::hex
                      << layout.codeFileOffset << std::dec << ", " << layout.codeSize
                      << " bytes)\n";
        }
        std::cout << "AOT32 artifact: " << outputPath << '\n'
                  << "Guest entry:     0x" << std::hex << report.guestEntryPoint << std::dec << '\n'
                  << "Entry mode:      "
                  << (report.entryMode == legacy32::AOT32BlockMode::Thumb ? "Thumb" : "ARM") << '\n'
                  << "Static seeds:    " << report.totalStaticSeedCount << '\n'
                  << "Function starts: " << report.functionStartSeedCount << '\n'
                  << "Exports:         " << report.exportSeedCount << '\n'
                  << "Symbol stubs:    " << report.symbolStubSeedCount << '\n'
                  << "ObjC IMPs:       " << report.objectiveCIMPSeedCount << '\n'
                  << "Compiled blocks: " << report.compiledBlockCount << '\n';
        return 0;
    }
#endif

    aot::AOTImageBuilder builder;
    std::vector<aot::AOTSegmentDescriptor> segments;
    const core::Status status = builder.build(inputPath, outputPath, segments);
    if (!status) {
        std::cerr << "mosaic-aot: " << status.message << '\n';
        return 1;
    }
    std::cout << "AOT image: " << outputPath << " (" << segments.size() << " segments)\n";
    return 0;
}
