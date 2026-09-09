/*
 * Mosaic — mapped cross-process surface slot writer implementation.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: secure POSIX file/mmap ownership for Mosaic SurfaceSlot frames.
 * Changelog:
 * - 2026-08-31: initial shared double-buffered BGRA writer.
 */
#include <mosaic/core/SurfaceSlotFile.h>

#include <mosaic/core/SurfaceSlot.h>

#include <atomic>
#include <cerrno>
#include <cstring>
#include <limits>
#include <string>
#include <system_error>
#include <utility>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace mosaic::core {
namespace {

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status ioError(std::string_view operation) {
#if defined(_WIN32)
    const std::error_code error(static_cast<int>(GetLastError()), std::system_category());
#else
    const std::error_code error(errno, std::generic_category());
#endif
    return core::Status::error(core::StatusCode::InternalError,
                               std::string(operation) + ": " + error.message());
}

void storeGeneration(uint32_t& slot, uint32_t value) {
    std::atomic_ref<uint32_t>(slot).store(value, std::memory_order_release);
}

uint32_t loadGeneration(const uint32_t& slot) {
    return std::atomic_ref<uint32_t>(const_cast<uint32_t&>(slot)).load(std::memory_order_acquire);
}

uint32_t loadGenerationRelaxed(const uint32_t& slot) {
    return std::atomic_ref<uint32_t>(const_cast<uint32_t&>(slot)).load(std::memory_order_relaxed);
}

bool validDimensions(uint32_t width, uint32_t height, uint32_t stride) noexcept {
    if (width == 0 || height == 0 || width > 8192u || height > 8192u) return false;
    if (width > std::numeric_limits<uint32_t>::max() / 4u) return false;
    const uint32_t minimumStride = width * 4u;
    return stride >= minimumStride && MosaicSurfaceSlotDoubleByteCount(height, stride) != 0;
}

uint32_t normalizedStride(uint32_t width, uint32_t stride) noexcept {
    if (stride != 0) return stride;
    return width <= std::numeric_limits<uint32_t>::max() / 4u ? width * 4u : 0u;
}

bool protocolSafePath(const std::filesystem::path& path) {
    const std::string value = path.string();
    return !value.empty() && value.find('\0') == std::string::npos &&
           value.find('\n') == std::string::npos && value.find('\r') == std::string::npos;
}

}  // namespace

SurfaceSlotFile::~SurfaceSlotFile() {
    close();
}

SurfaceSlotFile::SurfaceSlotFile(SurfaceSlotFile&& other) noexcept {
    moveFrom(std::move(other));
}

SurfaceSlotFile& SurfaceSlotFile::operator=(SurfaceSlotFile&& other) noexcept {
    if (this == &other) return *this;
    close();
    moveFrom(std::move(other));
    return *this;
}

void SurfaceSlotFile::moveFrom(SurfaceSlotFile&& other) noexcept {
    path_ = std::move(other.path_);
    fd_ = std::exchange(other.fd_, -1);
    mappingObject_ = std::exchange(other.mappingObject_, nullptr);
    mapping_ = std::exchange(other.mapping_, nullptr);
    mappedLength_ = std::exchange(other.mappedLength_, 0);
    windowKey_ = std::exchange(other.windowKey_, 0);
    width_ = std::exchange(other.width_, 0);
    height_ = std::exchange(other.height_, 0);
    stride_ = std::exchange(other.stride_, 0);
}

core::Status SurfaceSlotFile::open(std::filesystem::path path,
                                   uint64_t windowKey,
                                   uint32_t width,
                                   uint32_t height,
                                   uint32_t stride) {
    stride = normalizedStride(width, stride);
    if (windowKey == 0) return invalid("surface slot requires a non-zero window key");
    if (!path.is_absolute() || !protocolSafePath(path)) {
        return invalid("surface slot path must be a protocol-safe absolute path");
    }
    if (!validDimensions(width, height, stride)) {
        return invalid("surface slot dimensions or stride are invalid");
    }

    const auto parent = path.parent_path();
    if (parent.empty()) return invalid("surface slot path has no parent directory");
    std::error_code ec;
    std::filesystem::create_directories(parent, ec);
    if (ec) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "surface slot directory could not be created");
    }
    const auto state = std::filesystem::symlink_status(parent, ec);
    if (ec || !std::filesystem::is_directory(state) || std::filesystem::is_symlink(state)) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "surface slot parent must be a real directory");
    }

    close();

#if defined(_WIN32)
    HANDLE file = CreateFileA(path.string().c_str(), GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return ioError("surface slot open failed");
    path_ = std::move(path);
    fd_ = reinterpret_cast<intptr_t>(file);
#else
    int flags = O_RDWR | O_CREAT | O_CLOEXEC;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    const int fd = ::open(path.c_str(), flags, 0600);
    if (fd < 0) return ioError("surface slot open failed");

    struct stat attributes = {};
    if (fstat(fd, &attributes) != 0) {
        ::close(fd);
        return ioError("surface slot fstat failed");
    }
    if (!S_ISREG(attributes.st_mode)) {
        ::close(fd);
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "surface slot target is not a regular file");
    }
    (void)fchmod(fd, 0600);

    path_ = std::move(path);
    fd_ = fd;
#endif
    windowKey_ = windowKey;
    const auto status = remap(width, height, stride);
    if (!status) {
        close();
        return status;
    }
    return core::Status::ok();
}

core::Status SurfaceSlotFile::remap(uint32_t width,
                                    uint32_t height,
                                    uint32_t stride) {
    if (fd_ == -1 || windowKey_ == 0) {
        return invalid("surface slot must be open before mapping");
    }
    stride = normalizedStride(width, stride);
    if (!validDimensions(width, height, stride)) {
        return invalid("surface slot dimensions or stride are invalid");
    }

    const size_t byteCount = MosaicSurfaceSlotDoubleByteCount(height, stride);
#if defined(_WIN32)
    if (byteCount == 0) {
        return invalid("surface slot byte count is not representable");
    }
#else
    if (byteCount == 0 || byteCount > static_cast<size_t>(std::numeric_limits<off_t>::max())) {
        return invalid("surface slot byte count is not representable");
    }
#endif

    if (mapping_ != nullptr) {
#if defined(_WIN32)
        UnmapViewOfFile(mapping_);
        if (mappingObject_ != nullptr) {
            CloseHandle(static_cast<HANDLE>(mappingObject_));
            mappingObject_ = nullptr;
        }
#else
        munmap(mapping_, mappedLength_);
#endif
        mapping_ = nullptr;
        mappedLength_ = 0;
    }

#if defined(_WIN32)
    HANDLE file = reinterpret_cast<HANDLE>(fd_);
    LARGE_INTEGER size;
    size.QuadPart = static_cast<LONGLONG>(byteCount);
    if (!SetFilePointerEx(file, size, nullptr, FILE_BEGIN) || !SetEndOfFile(file)) {
        return ioError("surface slot resize failed");
    }
    HANDLE mapping = CreateFileMappingA(file, nullptr, PAGE_READWRITE, size.HighPart,
                                        size.LowPart, nullptr);
    if (mapping == nullptr) return ioError("surface slot mmap failed");
    void* address = MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, byteCount);
    if (address == nullptr) {
        CloseHandle(mapping);
        return ioError("surface slot mmap failed");
    }
    mappingObject_ = mapping;
#else
    if (ftruncate(static_cast<int>(fd_), static_cast<off_t>(byteCount)) != 0) {
        return ioError("surface slot resize failed");
    }
    void* address = mmap(nullptr, byteCount, PROT_READ | PROT_WRITE, MAP_SHARED,
                         static_cast<int>(fd_), 0);
    if (address == MAP_FAILED) {
        return ioError("surface slot mmap failed");
    }
#endif

    mapping_ = address;
    mappedLength_ = byteCount;
    width_ = width;
    height_ = height;
    stride_ = stride;

    std::memset(mapping_, 0, mappedLength_);
    auto* header = static_cast<MosaicSurfaceSlotHeader*>(mapping_);
    header->magic = MOSAIC_SURFACE_SLOT_MAGIC;
    header->version = MOSAIC_SURFACE_SLOT_VERSION;
    header->width = width_;
    header->height = height_;
    header->stride = stride_;
    header->window_key = windowKey_;
    storeGeneration(header->generation, 0u);
    return core::Status::ok();
}

core::Status SurfaceSlotFile::resize(uint32_t width,
                                     uint32_t height,
                                     uint32_t stride) {
    stride = normalizedStride(width, stride);
    if (valid() && width == width_ && height == height_ && stride == stride_) {
        return core::Status::ok();
    }
    return remap(width, height, stride);
}

core::Status SurfaceSlotFile::publishBGRA(std::span<const uint8_t> pixels,
                                          uint32_t sourceStride) {
    if (!valid()) return invalid("surface slot is not mapped");
    if (sourceStride < width_ * 4u) {
        return invalid("surface slot source stride is too small");
    }
    if (height_ > 0 && sourceStride > std::numeric_limits<size_t>::max() / height_) {
        return invalid("surface slot source byte count overflows");
    }
    const size_t requiredSource = static_cast<size_t>(sourceStride) * height_;
    if (pixels.size() < requiredSource) {
        return invalid("surface slot source frame is truncated");
    }

    auto* header = static_cast<MosaicSurfaceSlotHeader*>(mapping_);
    if (!MosaicSurfaceSlotHeaderIsValid(header, mappedLength_) ||
        header->window_key != windowKey_ || header->width != width_ ||
        header->height != height_ || header->stride != stride_) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "surface slot header changed unexpectedly");
    }

    uint32_t nextGeneration = loadGenerationRelaxed(header->generation) + 1u;
    if (nextGeneration == 0) nextGeneration = 1;
    const size_t destinationOffset = MosaicSurfaceSlotPixelOffsetForGeneration(
        nextGeneration, height_, stride_, mappedLength_);
    const size_t destinationBytes = MosaicSurfaceSlotBufferBytes(height_, stride_);
    if (destinationBytes == 0 || destinationOffset > mappedLength_ ||
        destinationBytes > mappedLength_ - destinationOffset) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "surface slot destination buffer is out of bounds");
    }

    auto* destination = static_cast<uint8_t*>(mapping_) + destinationOffset;
    const size_t copyBytes = static_cast<size_t>(width_) * 4u;
    for (uint32_t row = 0; row < height_; ++row) {
        uint8_t* target = destination + static_cast<size_t>(row) * stride_;
        const uint8_t* source = pixels.data() + static_cast<size_t>(row) * sourceStride;
        std::memcpy(target, source, copyBytes);
        if (stride_ > copyBytes) std::memset(target + copyBytes, 0, stride_ - copyBytes);
    }

    storeGeneration(header->generation, nextGeneration);
    return core::Status::ok();
}

uint32_t SurfaceSlotFile::generation() const noexcept {
    if (!valid()) return 0;
    const auto* header = static_cast<const MosaicSurfaceSlotHeader*>(mapping_);
    return loadGeneration(header->generation);
}

void SurfaceSlotFile::close() noexcept {
    if (mapping_ != nullptr && mappedLength_ != 0) {
#if defined(_WIN32)
        UnmapViewOfFile(mapping_);
        if (mappingObject_ != nullptr) {
            CloseHandle(static_cast<HANDLE>(mappingObject_));
            mappingObject_ = nullptr;
        }
#else
        munmap(mapping_, mappedLength_);
#endif
    }
    if (fd_ != -1) {
#if defined(_WIN32)
        CloseHandle(reinterpret_cast<HANDLE>(fd_));
#else
        ::close(static_cast<int>(fd_));
#endif
    }
    fd_ = -1;
    mappingObject_ = nullptr;
    mapping_ = nullptr;
    mappedLength_ = 0;
    windowKey_ = 0;
    width_ = 0;
    height_ = 0;
    stride_ = 0;
    path_.clear();
}

void SurfaceSlotFile::remove() noexcept {
    const std::filesystem::path oldPath = path_;
    close();
    if (!oldPath.empty()) {
        std::error_code ec;
        std::filesystem::remove(oldPath, ec);
    }
}

}  // namespace mosaic::core
