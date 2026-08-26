#pragma once

#include <cstdint>
#include <string>

#include <mosaic/aot/AOTImage.h>
#include <mosaic/core/Status.h>
#include <mosaic/exec/ExecutionProvider.h>

namespace mosaic::aot {

class AOTExecutionProvider final : public exec::ExecutionProvider {
public:
    core::Status loadImage(const std::string& aotPath);
    const AOTHeader& header() const { return header_; }
    const std::vector<AOTSegmentDescriptor>& segments() const { return segments_; }

    bool isAvailable() override;
    bool prepare() override;
    bool enableForProcess(pid_t targetPID) override;
    exec::JITCapabilities capabilities() override;

private:
    AOTHeader header_;
    std::vector<AOTSegmentDescriptor> segments_;
    bool loaded_ = false;
};

}  // namespace mosaic::aot
