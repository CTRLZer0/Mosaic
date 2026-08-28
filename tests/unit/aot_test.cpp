/*
 * Mosaic — AOT image and provider contract tests.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: AOT serialization, execution and provider lifecycle regression coverage.
 * Changelog:
 * - 2026-08-28: verify failed replacement images invalidate prior provider state.
 */
#include <filesystem>
#include <fstream>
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
    const auto invalidOutput = std::filesystem::temp_directory_path() /
        ("mosaic-aot-invalid-" + std::to_string(getpid()) + ".aot");
    struct TemporaryFiles {
        std::vector<std::filesystem::path> paths;
        ~TemporaryFiles() {
            for (const auto& path : paths) {
                std::error_code error;
                std::filesystem::remove(path, error);
            }
        }
    } temporary{{output, invalidOutput}};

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
    require(provider->isAvailable() && provider->isPrepared() &&
                provider->capabilities().fileBackedExec &&
                !provider->capabilities().jitEnabled,
            "AOT provider advertises only validated file-backed execution");

    mosaic::runtime::ApplicationRuntime runtime(provider);
    mosaic::runtime::ExecutionResult execution;
    require(static_cast<bool>(runtime.executeAOTImage(argv[1], output.string(), {},
                                                      execution)),
            "AOT runtime executes the generated image");
    require(execution.exitCode == 0, "AOT guest exits successfully");
    require(execution.fixupCount != 0, "AOT runtime applies guest fixups");

    // Loading a replacement is a state transition, not a non-destructive
    // probe. If validation fails, the provider must stop advertising the old
    // guest artifact rather than accidentally keeping it executable.
    {
        std::ofstream invalid(invalidOutput, std::ios::binary);
        invalid << "not-a-mosaic-aot-image";
    }
    require(!static_cast<bool>(provider->loadImage(invalidOutput.string())),
            "AOT provider rejects a malformed replacement image");
    require(!provider->isAvailable() && !provider->isPrepared() &&
                !provider->capabilities().fileBackedExec &&
                provider->segments().empty(),
            "failed AOT replacement clears stale executable provider state");

    std::cout << "mosaic AOT execution test passed\n";
    return 0;
}
