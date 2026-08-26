#include <mosaic/exec/ExecutableMemory.h>

#include <mosaic/exec/ScriptedRegions.h>

#include <libkern/OSCacheControl.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <limits>
#include <string>

namespace mosaic::exec {

namespace {

bool roundUp(size_t value, size_t alignment, size_t& result) {
    if (alignment == 0 || value > std::numeric_limits<size_t>::max() - (alignment - 1)) {
        return false;
    }
    result = (value + alignment - 1) & ~(alignment - 1);
    return true;
}

int posixProtections(int32_t machProtections) {
    int protections = PROT_NONE;
    if ((machProtections & 1) != 0) {
        protections |= PROT_READ;
    }
    if ((machProtections & 2) != 0) {
        protections |= PROT_WRITE;
    }
    if ((machProtections & 4) != 0) {
        protections |= PROT_EXEC;
    }
    return protections;
}

core::Status systemError(std::string_view operation) {
    return core::Status::error(core::StatusCode::InternalError,
                               std::string(operation) + ": " + std::strerror(errno));
}

}  // namespace

ExecutableMemory::~ExecutableMemory() {
    release();
}

ExecutableMemory::ExecutableMemory(ExecutableMemory&& other) noexcept
    : address_(other.address_),
      imageSize_(other.imageSize_),
      allocationSize_(other.allocationSize_),
      scripted_(other.scripted_) {
    other.address_ = nullptr;
    other.imageSize_ = 0;
    other.allocationSize_ = 0;
    other.scripted_ = false;
}

ExecutableMemory& ExecutableMemory::operator=(ExecutableMemory&& other) noexcept {
    if (this != &other) {
        release();
        address_ = other.address_;
        imageSize_ = other.imageSize_;
        allocationSize_ = other.allocationSize_;
        scripted_ = other.scripted_;
        other.address_ = nullptr;
        other.imageSize_ = 0;
        other.allocationSize_ = 0;
        other.scripted_ = false;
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
    const long pageSizeValue = sysconf(_SC_PAGESIZE);
    if (pageSizeValue <= 0) {
        return systemError("unable to query host page size");
    }
    const size_t pageSize = static_cast<size_t>(pageSizeValue);
    if (!roundUp(imageSize, pageSize, allocationSize_)) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "guest image allocation size overflows");
    }
    void* allocation = mmap(nullptr, allocationSize_, PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANON, -1, 0);
    if (allocation == MAP_FAILED) {
        allocationSize_ = 0;
        return systemError("unable to allocate guest image memory");
    }
    address_ = allocation;
    imageSize_ = imageSize;
    scripted_ = capabilities.scriptedRegions;
    return core::Status::ok();
}

core::Status ExecutableMemory::allocateFromFile(size_t imageSize, const char* filePath,
                                                uint64_t fileOffset) {
    release();
    if (imageSize == 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "cannot map an empty AOT image");
    }
    const long pageSizeValue = sysconf(_SC_PAGESIZE);
    if (pageSizeValue <= 0) {
        return systemError("unable to query host page size");
    }
    const size_t pageSize = static_cast<size_t>(pageSizeValue);
    if (fileOffset % pageSize != 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "AOT file offset is not page aligned");
    }
    if (!roundUp(imageSize, pageSize, allocationSize_)) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "AOT image mapping size overflows");
    }
    int fd = open(filePath, O_RDONLY);
    if (fd < 0) {
        return systemError("unable to open AOT image");
    }
    struct stat fileInfo {};
    if (fstat(fd, &fileInfo) != 0) {
        const auto status = systemError("unable to inspect AOT image");
        close(fd);
        allocationSize_ = 0;
        return status;
    }
    if (fileOffset > static_cast<uint64_t>(std::numeric_limits<off_t>::max()) ||
        fileOffset > static_cast<uint64_t>(fileInfo.st_size) ||
        allocationSize_ > static_cast<uint64_t>(fileInfo.st_size) - fileOffset) {
        close(fd);
        allocationSize_ = 0;
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "AOT file is smaller than its mapped payload");
    }
    void* allocation = mmap(nullptr, allocationSize_, PROT_READ, MAP_PRIVATE, fd,
                            static_cast<off_t>(fileOffset));
    close(fd);
    if (allocation == MAP_FAILED) {
        allocationSize_ = 0;
        return systemError("unable to map AOT image from file");
    }
    address_ = allocation;
    imageSize_ = imageSize;
    scripted_ = false;
    return core::Status::ok();
}

core::Status ExecutableMemory::installAndProtect(const loader::MappedImage& image) {
    if (address_ == nullptr || image.bytes().size() != imageSize_ ||
        image.loadAddress() != baseAddress()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "materialized image does not match executable allocation");
    }
    std::memcpy(address_, image.bytes().data(), image.bytes().size());
    return applySegmentProtections(image.info(), image.preferredBaseAddress());
}

core::Status ExecutableMemory::installAOTDataAndProtect(
    const loader::MappedImage& image) {
    if (address_ == nullptr || image.bytes().size() != imageSize_ ||
        image.loadAddress() != baseAddress()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "prepared AOT image does not match its file mapping");
    }
    const long pageSizeValue = sysconf(_SC_PAGESIZE);
    if (pageSizeValue <= 0) {
        return systemError("unable to query host page size");
    }
    const size_t pageSize = static_cast<size_t>(pageSizeValue);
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
        if (mprotect(writableStart, end - start, PROT_READ | PROT_WRITE) != 0) {
            return systemError("unable to make AOT data writable for fixups");
        }
        std::memcpy(mapped, prepared, static_cast<size_t>(segment.virtualSize));
    }
    return applySegmentProtections(image.info(), image.preferredBaseAddress());
}

core::Status ExecutableMemory::applySegmentProtections(
    const loader::ImageInfo& info, uint64_t preferredBaseAddress) {
    if (address_ == nullptr) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "no allocation to protect");
    }
    if (mprotect(address_, allocationSize_, PROT_NONE) != 0) {
        return systemError("unable to clear guest image protections");
    }

    const long pageSizeValue = sysconf(_SC_PAGESIZE);
    const size_t pageSize = static_cast<size_t>(pageSizeValue);
    for (const auto& segment : info.segments) {
        if (segment.name == "__PAGEZERO" || segment.virtualSize == 0) {
            continue;
        }
        const int protections = posixProtections(segment.initialProtection);
        if ((protections & PROT_WRITE) != 0 && (protections & PROT_EXEC) != 0) {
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
        if ((protections & PROT_EXEC) != 0 && scripted_) {
            if (!prepareScriptedRegion(segmentAddress, end - start)) {
                return core::Status::error(
                    core::StatusCode::InternalError,
                    "scripted region preparation failed for segment: " + segment.name);
            }
            continue;
        }
        if (mprotect(segmentAddress, end - start, protections) != 0) {
            return systemError("unable to apply guest segment protections");
        }
        if ((protections & PROT_EXEC) != 0) {
            sys_icache_invalidate(segmentAddress, end - start);
        }
    }
    return core::Status::ok();
}

void ExecutableMemory::release() {
    if (address_ != nullptr) {
        munmap(address_, allocationSize_);
    }
    address_ = nullptr;
    imageSize_ = 0;
    allocationSize_ = 0;
    scripted_ = false;
}

}  // namespace mosaic::exec
