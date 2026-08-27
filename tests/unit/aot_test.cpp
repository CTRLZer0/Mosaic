#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include <unistd.h>

#include <mosaic/aot/AOTExecutionProvider.h>
#include <mosaic/aot/AOTImage.h>
#include <mosaic/runtime/ApplicationRuntime.h>

#include "TestSupport.h"

int main(int argc, char** argv) {
    require(argc == 3, "AOT test receives a bundle and executable");

    const auto output = std::filesystem::temp_directory_path() /
        ("mosaic-aot-test-" + std::to_string(getpid()) + ".aot");
    struct TemporaryFile {
        std::filesystem::path path;
        ~TemporaryFile() {
            std::error_code error;
            std::filesystem::remove(path, error);
        }
    } temporary{output};

    mosaic::aot::AOTImageBuilder builder;
    std::vector<mosaic::aot::AOTSegmentDescriptor> segments;
    require(static_cast<bool>(builder.build(argv[2], output.string(), segments)),
            "AOT builder creates a normalized image");
    require(!segments.empty(), "AOT image contains loadable segments");

    mosaic::aot::AOTHeader header;
    std::vector<mosaic::aot::AOTSegmentDescriptor> describedSegments;
    require(static_cast<bool>(builder.describe(output.string(), header,
                                               describedSegments)),
            "AOT image validates after serialization");
    require(header.version == mosaic::aot::kAOTVersion,
            "AOT image uses the current format");
    require(header.payloadOffset % mosaic::aot::kAOTPayloadAlignment == 0,
            "AOT payload is executable-page aligned");
    require(describedSegments.size() == segments.size(),
            "AOT segment table survives serialization");

    auto provider = std::make_shared<mosaic::aot::AOTExecutionProvider>();
    require(static_cast<bool>(provider->prepareImage(argv[2], output.string())),
            "AOT provider builds and accepts an image in one operation");
    require(provider->isAvailable() && !provider->capabilities().jitEnabled,
            "AOT provider is available without JIT");

    mosaic::runtime::ApplicationRuntime runtime(provider);
    mosaic::runtime::ExecutionResult execution;
    require(static_cast<bool>(runtime.executeAOTImage(argv[1], output.string(), {},
                                                      execution)),
            "AOT runtime executes the generated image");
    require(execution.exitCode == 0, "AOT guest exits successfully");
    require(execution.fixupCount != 0, "AOT runtime applies guest fixups");

    std::cout << "mosaic AOT execution test passed\n";
    return 0;
}
