#include <mosaic/loader/MappedImage.h>

#include <algorithm>
#include <limits>

namespace mosaic::loader {

namespace {

bool rangeFits(uint64_t offset, uint64_t size, uint64_t limit) {
    return offset <= limit && size <= limit - offset;
}

}  // namespace

std::optional<size_t> MappedImage::offsetForVMAddress(uint64_t preferredAddress,
                                                      uint64_t size) const {
    const auto segment = std::find_if(info_.segments.begin(), info_.segments.end(),
                                      [preferredAddress, size](const SegmentInfo& candidate) {
        if (candidate.name == "__PAGEZERO" || candidate.virtualSize == 0 ||
            preferredAddress < candidate.virtualAddress) {
            return false;
        }
        return rangeFits(preferredAddress - candidate.virtualAddress, size,
                         candidate.virtualSize);
    });
    if (segment == info_.segments.end() || preferredAddress < preferredBaseAddress_) {
        return std::nullopt;
    }
    const uint64_t offset = preferredAddress - preferredBaseAddress_;
    if (!rangeFits(offset, size, bytes_.size())) {
        return std::nullopt;
    }
    return static_cast<size_t>(offset);
}

std::optional<uint64_t> MappedImage::runtimeAddressForVMAddress(
    uint64_t preferredAddress) const {
    if (!offsetForVMAddress(preferredAddress).has_value()) {
        return std::nullopt;
    }
    return loadAddress_ + (preferredAddress - preferredBaseAddress_);
}

std::optional<size_t> MappedImage::offsetForRuntimeAddress(uint64_t runtimeAddress,
                                                           uint64_t size) const {
    if (runtimeAddress < loadAddress_) {
        return std::nullopt;
    }
    const uint64_t runtimeOffset = runtimeAddress - loadAddress_;
    if (runtimeOffset > std::numeric_limits<uint64_t>::max() - preferredBaseAddress_) {
        return std::nullopt;
    }
    return offsetForVMAddress(preferredBaseAddress_ + runtimeOffset, size);
}

std::optional<uint64_t> MappedImage::runtimeAddressForFileOffset(uint64_t fileOffset) const {
    const auto segment = std::find_if(info_.segments.begin(), info_.segments.end(),
                                      [fileOffset](const SegmentInfo& candidate) {
        return candidate.fileSize > 0 && fileOffset >= candidate.fileOffset &&
               fileOffset - candidate.fileOffset < candidate.fileSize;
    });
    if (segment == info_.segments.end()) {
        return std::nullopt;
    }
    const uint64_t preferredAddress =
        segment->virtualAddress + (fileOffset - segment->fileOffset);
    return runtimeAddressForVMAddress(preferredAddress);
}

}  // namespace mosaic::loader
