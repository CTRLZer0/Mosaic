/*
 * Mosaic — portable Apple archive unpacker facade.
 * Copyright (C) 2026 seregonwar and Mosaic contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/packaging/archive/AppleArchiveUnpacker.h>

#include <mosaic/core/AtomicFile.h>

#include "archive/ArchiveInternal.h"

#include <algorithm>
#include <array>
#include <fstream>

namespace mosaic::packaging::archive {
using namespace detail;

namespace {

[[nodiscard]] bool isStoredEncoding(std::string_view encoding) {
    return encoding.empty() || encoding == "application/octet-stream";
}

[[nodiscard]] Status makeMemberReader(const std::filesystem::path& archive, const XarMember& member,
                                      std::uint64_t heapOffset,
                                      std::unique_ptr<SequentialReader>& reader) {
    if (!isStoredEncoding(member.encoding))
        return fail(ErrorCode::Unsupported,
                    "compressed XAR member encoding is not supported by portable core yet: " +
                        member.encoding);
    std::uint64_t absoluteOffset = 0;
    if (!checkedAdd(heapOffset, member.offset, absoluteOffset))
        return fail(ErrorCode::Bounds, "XAR member offset overflow");
    auto slice = std::make_unique<FileSliceReader>(archive, absoluteOffset, member.archivedLength);
    if (!slice->openStatus())
        return slice->openStatus();
    reader = std::move(slice);
    return Status::ok();
}

} // namespace

Status AppleArchiveUnpacker::unpackXip(const std::filesystem::path& xip,
                                       const std::filesystem::path& destination,
                                       const ExtractOptions& options, ExtractReport* report) {
    XarMember content;
    std::uint64_t heapOffset = 0;
    auto status = locateXarMember(xip, "Content", options, content, heapOffset);
    if (!status)
        return status;

    std::unique_ptr<SequentialReader> encoded;
    status = makeMemberReader(xip, content, heapOffset, encoded);
    if (!status)
        return status;
    std::unique_ptr<SequentialReader> decoded;
    status = makeApplePayloadReader(std::move(encoded), content.archivedLength, options, decoded);
    if (!status)
        return status;
    ExtractReport localReport;
    status = extractCpio(*decoded, destination, options, localReport);
    if (!status)
        return status;
    if (localReport.applicationBundles.empty())
        return fail(ErrorCode::Corrupt, "XIP was decoded but contains no macOS application bundle");
    if (report)
        *report = std::move(localReport);
    return Status::ok();
}

Status AppleArchiveUnpacker::unpackPackagePayload(const std::filesystem::path& pkg,
                                                  const std::filesystem::path& destination,
                                                  const ExtractOptions& options,
                                                  ExtractReport* report) {
    XarMember payload;
    std::uint64_t heapOffset = 0;
    auto status = locateXarMember(pkg, "Payload", options, payload, heapOffset);
    if (!status)
        return status;
    std::unique_ptr<SequentialReader> encoded;
    status = makeMemberReader(pkg, payload, heapOffset, encoded);
    if (!status)
        return status;
    std::unique_ptr<SequentialReader> decoded;
    status = makeApplePayloadReader(std::move(encoded), payload.archivedLength, options, decoded);
    if (!status) {
        if (status.code == ErrorCode::InvalidFormat)
            return fail(ErrorCode::Unsupported,
                        "package Payload is not a pbzx stream (legacy gzip payloads are "
                        "not decoded by the portable core yet)");
        return status;
    }
    ExtractReport localReport;
    status = extractCpio(*decoded, destination, options, localReport);
    if (!status)
        return status;
    if (report)
        *report = std::move(localReport);
    return Status::ok();
}

Status AppleArchiveUnpacker::containsXarMember(const std::filesystem::path& xar,
                                               std::string_view basename,
                                               bool& present,
                                               const ExtractOptions& options) {
    present = false;
    XarMember member;
    std::uint64_t heapOffset = 0;
    auto status = locateXarMember(xar, basename, options, member, heapOffset);
    if (status) {
        present = true;
        return Status::ok();
    }
    // A readable TOC without the member is a definite "absent"; structural
    // failures (not a XAR, truncated TOC, limits) are reported to the caller.
    if (status.code == ErrorCode::Corrupt &&
        status.message == "requested XAR member was not found")
        return Status::ok();
    return status;
}

Status AppleArchiveUnpacker::extractXarMember(const std::filesystem::path& xar,
                                              std::string_view basename,
                                              const std::filesystem::path& output,
                                              const ExtractOptions& options) {
    XarMember member;
    std::uint64_t heapOffset = 0;
    auto status = locateXarMember(xar, basename, options, member, heapOffset);
    if (!status)
        return status;
    std::unique_ptr<SequentialReader> reader;
    status = makeMemberReader(xar, member, heapOffset, reader);
    if (!status)
        return status;

    mosaic::core::AtomicFilePublisher publisher;
    const auto prepareStatus = mosaic::core::AtomicFilePublisher::prepare(output, publisher);
    if (!prepareStatus)
        return fail(ErrorCode::Io,
                    "cannot securely prepare XAR output file: " + prepareStatus.message);
    std::ofstream destination(publisher.temporaryPath(), std::ios::binary | std::ios::trunc);
    if (!destination)
        return fail(ErrorCode::Io, "cannot create XAR output file");
    std::array<std::byte, 256 * 1024> buffer{};
    std::uint64_t copied = 0;
    for (;;) {
        std::size_t amount = 0;
        status = reader->read(buffer, amount);
        if (!status)
            return status;
        if (amount == 0)
            break;
        destination.write(reinterpret_cast<const char*>(buffer.data()),
                          static_cast<std::streamsize>(amount));
        if (!destination)
            return fail(ErrorCode::Io, "failed writing XAR output file");
        copied += amount;
        if (options.progress)
            options.progress(copied, member.archivedLength);
    }
    destination.close();
    if (!destination || copied != member.archivedLength)
        return fail(ErrorCode::Corrupt, "XAR member copy ended at the wrong length");
    const auto commitStatus = publisher.commit();
    if (!commitStatus)
        return fail(ErrorCode::Io,
                    "cannot securely publish XAR output file: " + commitStatus.message);
    return Status::ok();
}

} // namespace mosaic::packaging::archive
