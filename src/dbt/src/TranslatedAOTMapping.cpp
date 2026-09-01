/*
 * Mosaic — read-only mapping for translated AOT artifacts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/dbt/TranslatedAOTMapping.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace mosaic::dbt {
namespace {

core::Status systemError(const char* operation) {
    return core::Status::error(core::StatusCode::InternalError,
                               std::string(operation) + ": " + std::strerror(errno));
}

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

}  // namespace

TranslatedAOTMapping::~TranslatedAOTMapping() {
    close();
}

TranslatedAOTMapping::TranslatedAOTMapping(TranslatedAOTMapping&& other) noexcept
    : mapping_(other.mapping_),
      mappingSize_(other.mappingSize_),
      description_(std::move(other.description_)) {
    other.mapping_ = nullptr;
    other.mappingSize_ = 0;
    other.description_ = {};
}

TranslatedAOTMapping& TranslatedAOTMapping::operator=(TranslatedAOTMapping&& other) noexcept {
    if (this == &other) return *this;
    close();
    mapping_ = other.mapping_;
    mappingSize_ = other.mappingSize_;
    description_ = std::move(other.description_);
    other.mapping_ = nullptr;
    other.mappingSize_ = 0;
    other.description_ = {};
    return *this;
}

core::Status TranslatedAOTMapping::open(const std::string& path) {
    close();

    TranslatedAOTDescription description;
    auto status = TranslatedAOTImage().describe(path, description);
    if (!status) return status;

    const int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) return systemError("unable to open translated AOT mapping");

    struct stat info {};
    if (fstat(fd, &info) != 0) {
        const auto failure = systemError("unable to stat translated AOT mapping");
        ::close(fd);
        return failure;
    }
    if (info.st_size <= 0 ||
        static_cast<uint64_t>(info.st_size) > std::numeric_limits<size_t>::max()) {
        ::close(fd);
        return invalid("translated AOT mapping size is invalid");
    }

    const size_t size = static_cast<size_t>(info.st_size);
    void* mapped = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
    ::close(fd);
    if (mapped == MAP_FAILED) return systemError("unable to map translated AOT read-only");

    // describe() and mmap() deliberately use independent file opens. Compare
    // the immutable metadata against the mapped bytes so an artifact replaced
    // between the two operations cannot pair stale descriptors with new code.
    const auto* bytes = static_cast<const uint8_t*>(mapped);
    const uint64_t tableBytes =
        description.header.blockCount * sizeof(TranslatedAOTBlockDescriptor);
    const uint64_t metadataBytes = description.header.blockTableOffset + tableBytes;
    if (metadataBytes > size ||
        std::memcmp(bytes, &description.header, sizeof(description.header)) != 0 ||
        std::memcmp(bytes + description.header.blockTableOffset,
                    description.blocks.data(), static_cast<size_t>(tableBytes)) != 0) {
        munmap(mapped, size);
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "translated AOT changed while it was being mapped");
    }

    mapping_ = mapped;
    mappingSize_ = size;
    description_ = std::move(description);
    return core::Status::ok();
}

void TranslatedAOTMapping::close() noexcept {
    if (mapping_ != nullptr) munmap(mapping_, mappingSize_);
    mapping_ = nullptr;
    mappingSize_ = 0;
    description_ = {};
}

std::span<const uint8_t> TranslatedAOTMapping::code() const {
    if (mapping_ == nullptr) return {};
    const auto& header = description_.header;
    if (header.codeOffset > mappingSize_ || header.codeSize > mappingSize_ - header.codeOffset) {
        return {};
    }
    const auto* bytes = static_cast<const uint8_t*>(mapping_);
    return {bytes + header.codeOffset, static_cast<size_t>(header.codeSize)};
}

std::span<const uint8_t> TranslatedAOTMapping::guestPayload() const {
    if (mapping_ == nullptr) return {};
    const auto& header = description_.header;
    if (header.guestPayloadOffset > mappingSize_ ||
        header.guestPayloadSize > mappingSize_ - header.guestPayloadOffset) {
        return {};
    }
    const auto* bytes = static_cast<const uint8_t*>(mapping_);
    return {bytes + header.guestPayloadOffset,
            static_cast<size_t>(header.guestPayloadSize)};
}

std::span<const uint8_t> TranslatedAOTMapping::codeForBlock(
    const TranslatedAOTBlockDescriptor& block) const {
    const auto bytes = code();
    if (block.hostCodeOffset > bytes.size() ||
        block.hostCodeSize > bytes.size() - block.hostCodeOffset) {
        return {};
    }
    return bytes.subspan(static_cast<size_t>(block.hostCodeOffset),
                         static_cast<size_t>(block.hostCodeSize));
}

const TranslatedAOTBlockDescriptor* TranslatedAOTMapping::findBlock(uint64_t guestPC) const {
    const auto& blocks = description_.blocks;
    const auto position = std::lower_bound(
        blocks.begin(), blocks.end(), guestPC,
        [](const TranslatedAOTBlockDescriptor& block, uint64_t pc) {
            return block.guestPC < pc;
        });
    return position != blocks.end() && position->guestPC == guestPC ? &*position : nullptr;
}

}  // namespace mosaic::dbt
