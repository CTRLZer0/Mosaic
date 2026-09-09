/*
 * Mosaic — internal portable Apple archive contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#include <mosaic/packaging/archive/AppleArchiveUnpacker.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace mosaic::packaging::archive::detail {

[[nodiscard]] inline Status fail(ErrorCode code, std::string message) {
    return Status{code, std::move(message)};
}
template <typename T>
[[nodiscard]] inline T loadBE(std::span<const std::byte> bytes,
                              std::size_t offset = 0) noexcept {
    using U = std::make_unsigned_t<T>;
    if (offset > bytes.size() || sizeof(T) > bytes.size() - offset) return T{};
    U value = 0;
    for (std::size_t index = 0; index < sizeof(T); ++index) {
        value = static_cast<U>((value << 8u) |
            std::to_integer<unsigned char>(bytes[offset + index]));
    }
    return static_cast<T>(value);
}

[[nodiscard]] inline bool checkedAdd(std::uint64_t left, std::uint64_t right,
                                     std::uint64_t& result) noexcept {
    if (right > std::numeric_limits<std::uint64_t>::max() - left) return false;
    result = left + right;
    return true;
}

class SequentialReader {
public:
    virtual ~SequentialReader() = default;
    [[nodiscard]] virtual Status read(std::span<std::byte> output,
                                      std::size_t& bytesRead) = 0;

    [[nodiscard]] Status readExact(std::span<std::byte> output) {
        std::size_t done = 0;
        while (done < output.size()) {
            std::size_t amount = 0;
            auto status = read(output.subspan(done), amount);
            if (!status) return status;
            if (amount == 0) return fail(ErrorCode::Corrupt, "archive stream is truncated");
            done += amount;
        }
        return Status::ok();
    }
};

class FileSliceReader final : public SequentialReader {
public:
    FileSliceReader(const std::filesystem::path& file,
                    std::uint64_t offset,
                    std::uint64_t length);

    [[nodiscard]] Status openStatus() const { return openStatus_; }
    [[nodiscard]] Status read(std::span<std::byte> output,
                              std::size_t& bytesRead) override;
    [[nodiscard]] std::uint64_t size() const noexcept { return length_; }
    [[nodiscard]] std::uint64_t position() const noexcept { return position_; }

private:
    std::ifstream stream_;
    std::uint64_t offset_ = 0;
    std::uint64_t length_ = 0;
    std::uint64_t position_ = 0;
    Status openStatus_;
};

struct XarMember {
    std::string path;
    std::string encoding;
    std::uint64_t offset = 0;
    std::uint64_t archivedLength = 0;
    std::uint64_t unpackedSize = 0;
};

[[nodiscard]] Status locateXarMember(const std::filesystem::path& xar,
                                     std::string_view basename,
                                     const ExtractOptions& options,
                                     XarMember& member,
                                     std::uint64_t& heapOffset);

[[nodiscard]] Status makeApplePayloadReader(
    std::unique_ptr<SequentialReader> encoded,
    std::uint64_t encodedSize,
    const ExtractOptions& options,
    std::unique_ptr<SequentialReader>& decoded);
[[nodiscard]] Status extractCpio(SequentialReader& input,
                                 const std::filesystem::path& destination,
                                 const ExtractOptions& options,
                                 ExtractReport& report);

[[nodiscard]] bool isSafeRelativeArchivePath(std::string_view path,
                                             std::vector<std::string>& components);
[[nodiscard]] bool symlinkTargetStaysInside(std::string_view linkPath,
                                            std::string_view target);
[[nodiscard]] std::filesystem::path appendComponents(
    const std::filesystem::path& root,
    const std::vector<std::string>& components);

} // namespace mosaic::packaging::archive::detail
