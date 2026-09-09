/*
 * Mosaic — AOT execution provider.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: lifecycle adapter for validated file-backed AOT images.
 * Changelog:
 * - 2026-08-27: align provider metadata with automatic preparation.
 */
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include <mosaic/aot/AOTImage.h>
#include <mosaic/core/Status.h>
#include <mosaic/exec/ExecutionProvider.h>

namespace mosaic::aot {

class AOTExecutionProvider final : public exec::ExecutionProvider {
public:
    /// Build and validate an AOT image in one operation. The generated image
    /// becomes the provider's prepared artifact only after validation passes.
    core::Status prepareImage(const std::string& guestExecutablePath,
                              const std::string& outputPath);
    core::Status loadImage(const std::string& aotPath);
    const AOTHeader& header() const { return header_; }
    const std::vector<AOTSegmentDescriptor>& segments() const { return segments_; }

    bool isAvailable() override;
    bool prepare() override;
    bool enableForProcess(mosaic::platform::ProcessId targetPID) override;
    exec::JITCapabilities capabilities() override;
    exec::ProviderKind kind() const override { return exec::ProviderKind::AOT; }
    std::string_view name() const override { return "AOT"; }
    bool isPrepared() const override { return loaded_; }

private:
    AOTHeader header_;
    std::vector<AOTSegmentDescriptor> segments_;
    bool loaded_ = false;
};

}  // namespace mosaic::aot
