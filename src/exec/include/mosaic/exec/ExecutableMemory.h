#pragma once

#include <cstddef>
#include <cstdint>

#include <mosaic/core/Status.h>
#include <mosaic/exec/ExecutionProvider.h>
#include <mosaic/loader/MappedImage.h>

namespace mosaic::exec {

class ExecutableMemory {
public:
    ExecutableMemory() = default;
    ~ExecutableMemory();

    ExecutableMemory(const ExecutableMemory&) = delete;
    ExecutableMemory& operator=(const ExecutableMemory&) = delete;
    ExecutableMemory(ExecutableMemory&& other) noexcept;
    ExecutableMemory& operator=(ExecutableMemory&& other) noexcept;

    core::Status allocate(size_t imageSize, const JITCapabilities& capabilities);

    core::Status allocateFromFile(size_t imageSize, const char* filePath,
                                  uint64_t fileOffset);

    core::Status installAndProtect(const loader::MappedImage& image);
    core::Status installAOTDataAndProtect(const loader::MappedImage& image);

    uint64_t baseAddress() const { return reinterpret_cast<uint64_t>(address_); }
    size_t size() const { return imageSize_; }
    bool isAllocated() const { return address_ != nullptr; }

private:
    core::Status applySegmentProtections(const loader::ImageInfo& info,
                                         uint64_t preferredBaseAddress,
                                         bool unprotectAllocation);
    void release();

    void* address_ = nullptr;
    size_t imageSize_ = 0;
    size_t allocationSize_ = 0;
    bool scripted_ = false;
    bool fileBacked_ = false;
};

}  // namespace mosaic::exec
