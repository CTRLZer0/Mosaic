// mosaic-aot: build native AOT artifacts for Mosaic guests.
#include <iostream>
#include <string>
#include <vector>

#include <mosaic/aot/AOTImage.h>

#if defined(MOSAIC_AOT_LEGACY32)
#include <AOT32Compiler.h>
#include <mosaic/loader/MachO32Inspector.h>
#include <mosaic/loader/MachOLoader.h>
#endif

using namespace mosaic;

int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "Usage: mosaic-aot <guest-executable> <output>\n"
                     "Builds an ARM64 AOT image or an ARM32->AArch64 .mo32 artifact.\n";
        return 64;
    }

#if defined(MOSAIC_AOT_LEGACY32)
    loader::ImageInfo legacyImage;
    const auto legacyInspection = loader::MachO32Inspector().inspectImage(argv[1], legacyImage);
    if (legacyInspection && loader::is32BitArchitecture(legacyImage.architecture)) {
        legacy32::AOT32CompileConfig config;
        legacy32::AOT32CompileReport report;
        const auto status = legacy32::AOT32Compiler::compileExecutableToFile(
            argv[1], argv[2], config, &report);
        if (!status) {
            std::cerr << "mosaic-aot: ARM32 compilation failed: " << status.message << '\n';
            return 1;
        }
        std::cout << "AOT32 artifact: " << argv[2] << '\n'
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
    const core::Status status = builder.build(argv[1], argv[2], segments);
    if (!status) {
        std::cerr << "mosaic-aot: " << status.message << '\n';
        return 1;
    }
    std::cout << "AOT image: " << argv[2] << " (" << segments.size() << " segments)\n";
    return 0;
}
