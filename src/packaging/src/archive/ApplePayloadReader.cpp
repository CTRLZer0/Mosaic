/*
 * Mosaic — Apple pbz{codec} streaming payload decoder.
 * Copyright (C) 2026 seregonwar and Mosaic contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include "ArchiveInternal.h"

#include <mosaic/core/Deflate.h>

#include <lzma.h>

#include <algorithm>
#include <array>
#include <cstring>

namespace mosaic::packaging::archive::detail {
namespace {

class PbzReader final : public SequentialReader {
public:
    PbzReader(std::unique_ptr<SequentialReader> input,
              std::uint64_t encodedSize,
              char codec,
              std::uint64_t blockSize,
              ExtractOptions options)
        : input_(std::move(input)), encodedSize_(encodedSize), codec_(codec),
          blockSize_(blockSize), options_(std::move(options)) {}
    [[nodiscard]] Status read(std::span<std::byte> output,
                              std::size_t& bytesRead) override {
        bytesRead = 0;
        while (bytesRead < output.size()) {
            if (blockPosition_ == block_.size()) {
                auto status = loadBlock();
                if (!status) return status;
                if (eof_) break;
            }
            const auto amount = std::min(output.size() - bytesRead,
                                         block_.size() - blockPosition_);
            std::memcpy(output.data() + bytesRead,
                        block_.data() + blockPosition_, amount);
            blockPosition_ += amount;
            bytesRead += amount;
        }
        return Status::ok();
    }

private:
    [[nodiscard]] Status loadBlock() {
        std::array<std::byte, 16> header{};
        std::size_t got = 0;
        auto status = input_->read(header, got);
        if (!status) return status;
        if (got == 0) {
            eof_ = true;
            reportProgress();
            return Status::ok();
        }
        consumed_ += got;
        if (got < header.size()) {
            status = input_->readExact(std::span<std::byte>(header).subspan(got));
            if (!status) return fail(ErrorCode::Corrupt, "truncated Apple block header");
            consumed_ += header.size() - got;
        }
        const auto unpacked = loadBE<std::uint64_t>(header, 0);
        const auto packed = loadBE<std::uint64_t>(header, 8);
        if (unpacked == 0 || unpacked > blockSize_ ||
            unpacked > options_.maxBlockBytes || packed == 0 ||
            packed > options_.maxCompressedBlockBytes ||
            unpacked > std::numeric_limits<std::size_t>::max() ||
            packed > std::numeric_limits<std::size_t>::max())
            return fail(ErrorCode::LimitExceeded, "Apple block sizes exceed configured limits");

        std::vector<std::byte> encoded(static_cast<std::size_t>(packed));
        status = input_->readExact(encoded);
        if (!status) return fail(ErrorCode::Corrupt, "truncated Apple compressed block");
        consumed_ += packed;
        block_.assign(static_cast<std::size_t>(unpacked), std::byte{0});
        blockPosition_ = 0;

        if (packed == unpacked) {
            std::memcpy(block_.data(), encoded.data(), block_.size());
            reportProgress();
            return Status::ok();
        }
        bool decoded = false;
        if (codec_ == 'x') {
            std::uint64_t memoryLimit = std::max<std::uint64_t>(
                256ull * 1024ull * 1024ull, options_.maxBlockBytes * 4ull);
            std::size_t inputPosition = 0;
            std::size_t outputPosition = 0;
            const auto result = lzma_stream_buffer_decode(
                &memoryLimit, 0, nullptr,
                reinterpret_cast<const std::uint8_t*>(encoded.data()),
                &inputPosition, encoded.size(),
                reinterpret_cast<std::uint8_t*>(block_.data()),
                &outputPosition, block_.size());
            decoded = result == LZMA_OK && inputPosition == encoded.size() &&
                      outputPosition == block_.size();
        } else if (codec_ == 'z') {
            decoded = mosaic::core::inflateZlibExact(encoded, block_);
        } else if (codec_ == '4' || codec_ == 'e') {
            return fail(ErrorCode::Unsupported,
                        "PBZ4/LZFSE payload codec is not yet available in portable core");
        }
        if (!decoded) {
            block_.clear();
            return fail(ErrorCode::Corrupt, "Apple compressed block failed validation");
        }
        reportProgress();
        return Status::ok();
    }
    void reportProgress() const {
        if (!options_.progress) return;
        options_.progress(std::min(consumed_, encodedSize_), encodedSize_);
    }

    std::unique_ptr<SequentialReader> input_;
    std::uint64_t encodedSize_ = 0;
    char codec_ = 0;
    std::uint64_t blockSize_ = 0;
    ExtractOptions options_;
    std::uint64_t consumed_ = 12;
    std::vector<std::byte> block_;
    std::size_t blockPosition_ = 0;
    bool eof_ = false;
};

} // namespace

Status makeApplePayloadReader(std::unique_ptr<SequentialReader> encoded,
                              std::uint64_t encodedSize,
                              const ExtractOptions& options,
                              std::unique_ptr<SequentialReader>& decoded) {
    if (!encoded || encodedSize < 12)
        return fail(ErrorCode::InvalidFormat, "Apple payload is too small");
    std::array<std::byte, 4> magic{};
    auto status = encoded->readExact(magic);
    if (!status) return status;
    const auto* p = reinterpret_cast<const unsigned char*>(magic.data());
    if (p[0] != 'p' || p[1] != 'b' || p[2] != 'z' ||
        (p[3] != 'x' && p[3] != 'z' && p[3] != '4' && p[3] != 'e'))
        return fail(ErrorCode::InvalidFormat,
                    "XIP Content is not an Apple pbz{codec} payload");
    std::array<std::byte, 8> sizeBytes{};
    status = encoded->readExact(sizeBytes);
    if (!status) return fail(ErrorCode::Corrupt, "truncated Apple payload header");
    const auto blockSize = loadBE<std::uint64_t>(sizeBytes);
    if (blockSize == 0 || blockSize > options.maxBlockBytes)
        return fail(ErrorCode::LimitExceeded, "Apple payload block size exceeds configured limit");
    decoded = std::make_unique<PbzReader>(std::move(encoded), encodedSize,
                                          static_cast<char>(p[3]), blockSize, options);
    return Status::ok();
}

} // namespace mosaic::packaging::archive::detail
