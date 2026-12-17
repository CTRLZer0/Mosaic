#include <mosaic/exec/ExecutableMemory.h>

#include <mosaic/exec/ScriptedRegions.h>
#include <mosaic/platform/Memory.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace mosaic::exec {

namespace {

bool roundUp(size_t value, size_t alignment, size_t& result) {
    if (alignment == 0 || value > std::numeric_limits<size_t>::max() - (alignment - 1)) {
        return false;
    }
    result = (value + alignment - 1) & ~(alignment - 1);
    return true;
}

platform::MemoryProtect hostProtect(int32_t machProtections) {
    const bool read = (machProtections & 1) != 0;
    const bool write = (machProtections & 2) != 0;
    const bool execute = (machProtections & 4) != 0;
    if (execute) return platform::MemoryProtect::ReadExecute;
    if (write || read) {
        return write ? platform::MemoryProtect::ReadWrite : platform::MemoryProtect::Read;
    }
    return platform::MemoryProtect::None;
}

core::Status systemError(std::string_view operation) {
    return core::Status::error(core::StatusCode::InternalError, std::string(operation));
}

}  // namespace

ExecutableMemory::~ExecutableMemory() {
    release();
}

ExecutableMemory::ExecutableMemory(ExecutableMemory&& other) noexcept
    : address_(other.address_),
      imageSize_(other.imageSize_),
      allocationSize_(other.allocationSize_),
      scripted_(other.scripted_),
      fileBacked_(other.fileBacked_) {
    other.address_ = nullptr;
    other.imageSize_ = 0;
    other.allocationSize_ = 0;
    other.scripted_ = false;
    other.fileBacked_ = false;
}

ExecutableMemory& ExecutableMemory::operator=(ExecutableMemory&& other) noexcept {
    if (this != &other) {
        release();
        address_ = other.address_;
        imageSize_ = other.imageSize_;
        allocationSize_ = other.allocationSize_;
        scripted_ = other.scripted_;
        fileBacked_ = other.fileBacked_;
        other.address_ = nullptr;
        other.imageSize_ = 0;
        other.allocationSize_ = 0;
        other.scripted_ = false;
        other.fileBacked_ = false;
    }
    return *this;
}

core::Status ExecutableMemory::allocate(size_t imageSize,
                                        const JITCapabilities& capabilities) {
    release();
    if (!capabilities.jitEnabled && !capabilities.fileBackedExec) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "execution provider has not enabled executable memory");
    }
    if (imageSize == 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "cannot allocate an empty guest image");
    }
    if (!platform::roundUpToPage(imageSize, allocationSize_)) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "guest image allocation size overflows");
    }
    // Reserve the virtual span only. Guest images (especially shared-cache
    // extractions) can span gigabytes of hole-punched address space; actual
    // pages are committed and populated per materialized segment by
    // installAndProtect().
    void* allocation = platform::reserveAnonymous(allocationSize_);
    if (allocation == nullptr) {
        allocationSize_ = 0;
        return systemError("unable to allocate guest image memory");
    }
    address_ = allocation;
    imageSize_ = imageSize;
    scripted_ = capabilities.scriptedRegions;
    fileBacked_ = false;
    return core::Status::ok();
}

core::Status ExecutableMemory::allocateFromFile(size_t imageSize, const char* filePath,
                                                uint64_t fileOffset) {
    release();
    if (imageSize == 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "cannot map an empty AOT image");
    }
    const size_t page = platform::pageSize();
    if (page == 0 || fileOffset % page != 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "AOT file offset is not page aligned");
    }
    if (!platform::roundUpToPage(imageSize, allocationSize_)) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "AOT image mapping size overflows");
    }
    std::string error;
    void* allocation = platform::mapFileReadOnly(filePath, fileOffset, allocationSize_, error);
    if (allocation == nullptr) {
        allocationSize_ = 0;
        return core::Status::error(core::StatusCode::InternalError, error);
    }
    address_ = allocation;
    imageSize_ = imageSize;
    scripted_ = false;
    fileBacked_ = true;
    return core::Status::ok();
}

core::Status ExecutableMemory::installAndProtect(const loader::MappedImage& image) {
    if (address_ == nullptr || imageSize_ == 0 ||
        image.loadAddress() != baseAddress() ||
        image.virtualSpanSize() > imageSize_) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "materialized image does not match executable allocation");
    }
    const size_t pageSize = platform::pageSize();
    if (pageSize == 0) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "host page size is unavailable");
    }
    struct SegmentCopy {
        size_t startPage = 0;
        size_t endPage = 0;
        size_t destinationOffset = 0;
        size_t storageOffset = 0;
        size_t size = 0;
    };
    std::vector<SegmentCopy> copies;
    for (const auto& segment : image.materializedSegmentRanges()) {
        if (segment.virtualAddress < image.preferredBaseAddress() ||
            segment.virtualAddress >
                std::numeric_limits<uint64_t>::max() - segment.virtualSize) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "materialized segment virtual range overflows");
        }
        const uint64_t segmentOffset =
            segment.virtualAddress - image.preferredBaseAddress();
        if (segmentOffset > imageSize_ ||
            segment.virtualSize > imageSize_ - segmentOffset) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "materialized segment exceeds guest allocation");
        }
        if (segment.storageOffset > image.bytes().size() ||
            segment.virtualSize > image.bytes().size() - segment.storageOffset) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "materialized segment storage is truncated");
        }
        if (segmentOffset > std::numeric_limits<size_t>::max() ||
            segment.virtualSize > std::numeric_limits<size_t>::max()) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "materialized segment exceeds host limits");
        }
        const size_t start = static_cast<size_t>(segmentOffset) & ~(pageSize - 1);
        size_t end = 0;
        if (!roundUp(static_cast<size_t>(segmentOffset) +
                         static_cast<size_t>(segment.virtualSize),
                     pageSize, end) ||
            end > allocationSize_ || start > end) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "materialized segment protection range overflows");
        }
        copies.push_back(SegmentCopy{
            start, end, static_cast<size_t>(segmentOffset),
            static_cast<size_t>(segment.storageOffset),
            static_cast<size_t>(segment.virtualSize)});
    }
    std::sort(copies.begin(), copies.end(),
              [](const SegmentCopy& left, const SegmentCopy& right) {
                  return left.startPage < right.startPage;
              });
    size_t committedEnd = 0;
    for (const auto& copy : copies) {
        if (copy.endPage <= committedEnd) continue;
        const size_t commitStart = std::max(copy.startPage, committedEnd);
        auto* destinationBase = static_cast<uint8_t*>(address_) + commitStart;
        if (!platform::commitAnonymous(destinationBase, copy.endPage - commitStart,
                                       platform::MemoryProtect::ReadWrite)) {
            return systemError("unable to commit guest image segment memory");
        }
        committedEnd = copy.endPage;
    }
    for (const auto& copy : copies) {
        std::memcpy(static_cast<uint8_t*>(address_) + copy.destinationOffset,
                    image.bytes().data() + copy.storageOffset, copy.size);
    }
    return applySegmentProtections(image.info(), image.preferredBaseAddress(), false);
}

core::Status ExecutableMemory::installAOTDataAndProtect(
    const loader::MappedImage& image) {
    if (!image.isContiguous()) {
        return core::Status::error(
            core::StatusCode::Unsupported,
            "AOT images require contiguous Mach-O segments");
    }
    if (address_ == nullptr || image.bytes().size() != imageSize_ ||
        image.loadAddress() != baseAddress()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "prepared AOT image does not match its file mapping");
    }
    const size_t pageSize = platform::pageSize();
    for (const auto& segment : image.info().segments) {
        if (segment.name == "__PAGEZERO" || segment.virtualSize == 0) {
            continue;
        }
        if (segment.virtualAddress < image.preferredBaseAddress()) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "AOT segment precedes the preferred image base");
        }
        const uint64_t segmentOffset =
            segment.virtualAddress - image.preferredBaseAddress();
        if (segmentOffset > imageSize_ || segment.virtualSize > imageSize_ - segmentOffset) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "AOT segment exceeds its file mapping");
        }
        const bool executable = (segment.initialProtection & 0x4) != 0;
        const auto* prepared = image.bytes().data() + segmentOffset;
        auto* mapped = static_cast<uint8_t*>(address_) + segmentOffset;
        if (executable) {
            if (std::memcmp(mapped, prepared, static_cast<size_t>(segment.virtualSize)) != 0) {
                return core::Status::error(
                    core::StatusCode::IntegrityFailure,
                    "AOT fixups would modify executable code in segment: " + segment.name);
            }
            continue;
        }
        const size_t start = static_cast<size_t>(segmentOffset) & ~(pageSize - 1);
        size_t end = 0;
        if (!roundUp(static_cast<size_t>(segmentOffset + segment.virtualSize), pageSize, end) ||
            end > allocationSize_) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "AOT writable segment range overflows");
        }
        auto* writableStart = static_cast<uint8_t*>(address_) + start;
        if (!platform::protectMemory(writableStart, end - start,
                                     platform::MemoryProtect::ReadWrite)) {
            return systemError("unable to make AOT data writable for fixups");
        }
        std::memcpy(mapped, prepared, static_cast<size_t>(segment.virtualSize));
    }
    return applySegmentProtections(image.info(), image.preferredBaseAddress(), true);
}

core::Status ExecutableMemory::applySegmentProtections(
    const loader::ImageInfo& info, uint64_t preferredBaseAddress,
    bool unprotectAllocation) {
    if (address_ == nullptr) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "no allocation to protect");
    }
    if (unprotectAllocation &&
        !platform::protectMemory(address_, allocationSize_,
                                 platform::MemoryProtect::None)) {
        return systemError("unable to clear guest image protections");
    }

    const size_t pageSize = platform::pageSize();
    for (const auto& segment : info.segments) {
        if (segment.name == "__PAGEZERO" || segment.virtualSize == 0) {
            continue;
        }
        if ((segment.initialProtection & 2) != 0 && (segment.initialProtection & 4) != 0) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "guest segment requests writable executable memory: " +
                                           segment.name);
        }
        if (segment.virtualAddress < preferredBaseAddress) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "guest segment precedes the preferred image base");
        }
        const uint64_t segmentOffset = segment.virtualAddress - preferredBaseAddress;
        if (segmentOffset > imageSize_ || segment.virtualSize > imageSize_ - segmentOffset) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "guest segment exceeds executable allocation");
        }
        const size_t start = static_cast<size_t>(segmentOffset) & ~(pageSize - 1);
        size_t end = 0;
        if (!roundUp(static_cast<size_t>(segmentOffset + segment.virtualSize), pageSize, end) ||
            end > allocationSize_) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "guest segment protection range overflows");
        }
        auto* segmentAddress = static_cast<uint8_t*>(address_) + start;
        const auto protections = hostProtect(segment.initialProtection);
        const bool executable = protections == platform::MemoryProtect::ReadExecute;
        if (executable && scripted_) {
            if (!prepareScriptedRegion(segmentAddress, end - start)) {
                return core::Status::error(
                    core::StatusCode::InternalError,
                    "scripted region preparation failed for segment: " + segment.name);
            }
            continue;
        }
        if (!platform::protectMemory(segmentAddress, end - start, protections)) {
            return systemError("unable to apply guest segment protections");
        }
        if (executable) {
            platform::flushInstructionCache(segmentAddress, end - start);
        }
    }
    return core::Status::ok();
}

void ExecutableMemory::release() {
    if (address_ != nullptr && std::getenv("MOSAIC_TRACE_MEM") != nullptr) {
        std::fprintf(stderr,
                     "[MosaicExecRelease] addr=%p alloc=0x%zx image=0x%zx fileBacked=%d\n",
                     address_, allocationSize_, imageSize_,
                     fileBacked_ ? 1 : 0);
        std::fflush(stderr);
    }
    if (address_ != nullptr) {
        if (fileBacked_) {
            platform::unmapFile(address_, allocationSize_);
        } else {
            platform::deallocateAnonymous(address_, allocationSize_);
        }
    }
    address_ = nullptr;
    imageSize_ = 0;
    allocationSize_ = 0;
    scripted_ = false;
    fileBacked_ = false;
}

}  // namespace mosaic::exec
