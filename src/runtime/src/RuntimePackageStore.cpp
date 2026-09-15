/*
 * Mosaic — atomic runtime package store implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Same-volume staging, persisted manifests, atomic activation and rollback.
 * Changelog:
 * - 2026-08-29: persist/read canonical manifests for restart-safe runtime discovery.
 * - 2026-08-29: initial implementation.
 */
#include <mosaic/runtime/RuntimePackageStore.h>
#include <mosaic/core/AtomicFile.h>

#include <cctype>
#include <fstream>
#include <random>
#include <sstream>

namespace mosaic::runtime {
namespace {

using mosaic::core::Status;
using mosaic::core::StatusCode;

std::string randomSuffix() {
    std::random_device source;
    std::mt19937_64 generator(source());
    return std::to_string(generator());
}

bool pathContained(const std::filesystem::path& root, const std::filesystem::path& candidate) {
    const auto normalizedRoot = root.lexically_normal();
    const auto normalizedCandidate = candidate.lexically_normal();
    auto rootIt = normalizedRoot.begin();
    auto candidateIt = normalizedCandidate.begin();
    for (; rootIt != normalizedRoot.end(); ++rootIt, ++candidateIt) {
        if (candidateIt == normalizedCandidate.end() || *rootIt != *candidateIt) return false;
    }
    return true;
}

Status ensureDirectoryHierarchy(const std::filesystem::path& root,
                                std::initializer_list<std::string_view> components) {
    std::error_code ec;
    auto status = std::filesystem::symlink_status(root, ec);
    if (ec && ec != std::errc::no_such_file_or_directory)
        return Status::error(StatusCode::IntegrityFailure, "runtime store root cannot be inspected");
    if (!std::filesystem::exists(status)) {
        ec.clear();
        std::filesystem::create_directories(root, ec);
        if (ec) return Status::error(StatusCode::InternalError, "runtime store root cannot be created");
        status = std::filesystem::symlink_status(root, ec);
    }
    if (ec || std::filesystem::is_symlink(status) || !std::filesystem::is_directory(status))
        return Status::error(StatusCode::IntegrityFailure, "runtime store root is unsafe");

    std::filesystem::path current = root;
    for (std::string_view component : components) {
        current /= std::string(component);
        ec.clear();
        auto currentStatus = std::filesystem::symlink_status(current, ec);
        if (ec && ec != std::errc::no_such_file_or_directory)
            return Status::error(StatusCode::IntegrityFailure, "runtime store directory cannot be inspected");
        if (!std::filesystem::exists(currentStatus)) {
            ec.clear();
            if (!std::filesystem::create_directory(current, ec) || ec)
                return Status::error(StatusCode::InternalError, "runtime store directory cannot be created");
            currentStatus = std::filesystem::symlink_status(current, ec);
        }
        if (ec || std::filesystem::is_symlink(currentStatus) ||
            !std::filesystem::is_directory(currentStatus))
            return Status::error(StatusCode::IntegrityFailure, "runtime store directory is unsafe");
    }
    return Status::ok();
}

Status validateStagedTree(const std::filesystem::path& staged) {
    std::error_code ec;
    const auto canonicalRoot = std::filesystem::canonical(staged, ec);
    if (ec) return Status::error(StatusCode::IntegrityFailure, "runtime staging root cannot be canonicalized");
    std::filesystem::recursive_directory_iterator iterator(staged, ec), end;
    if (ec) return Status::error(StatusCode::IntegrityFailure, "runtime staging tree cannot be inspected");
    while (iterator != end) {
        const auto path = iterator->path();
        const auto status = std::filesystem::symlink_status(path, ec);
        if (ec) return Status::error(StatusCode::IntegrityFailure, "runtime staging entry cannot be inspected");
        if (std::filesystem::is_symlink(status)) {
            const auto target = std::filesystem::read_symlink(path, ec);
            if (ec || target.is_absolute())
                return Status::error(StatusCode::IntegrityFailure, "runtime staging contains unsafe symlink");
            const auto resolved = std::filesystem::canonical(path, ec);
            if (ec || !pathContained(canonicalRoot, resolved))
                return Status::error(StatusCode::IntegrityFailure, "runtime staging symlink escapes package tree");
            iterator.disable_recursion_pending();
        } else if (std::filesystem::is_regular_file(status)) {
            if (std::filesystem::hard_link_count(path, ec) != 1 || ec)
                return Status::error(StatusCode::IntegrityFailure, "runtime staging contains unsafe hard link");
        } else if (!std::filesystem::is_directory(status)) {
            return Status::error(StatusCode::IntegrityFailure, "runtime staging contains unsupported file type");
        }
        iterator.increment(ec);
        if (ec) return Status::error(StatusCode::IntegrityFailure, "runtime staging tree changed during inspection");
    }
    return Status::ok();
}

}  // namespace

RuntimePackageStore::RuntimePackageStore(std::filesystem::path root)
    : root_(std::move(root)) {}

bool RuntimePackageStore::validComponent(std::string_view value) const {
    if (value.empty()) return false;
    for (unsigned char c : value) {
        if (!(std::isalnum(c) || c == '.' || c == '_' || c == '-')) return false;
    }
    return value != "." && value != "..";
}

Status RuntimePackageStore::prepare() {
    return ensureDirectoryHierarchy(root_, {".staging"});
}

std::filesystem::path RuntimePackageStore::createStagingPath(std::string_view packageID,
                                                             std::string_view version) const {
    if (!validComponent(packageID) || !validComponent(version)) return {};
    return root_ / ".staging" /
        (std::string(packageID) + "-" + std::string(version) + "-" + randomSuffix());
}

std::filesystem::path RuntimePackageStore::packageVersionRoot(
    std::string_view packageID, std::string_view version) const {
    if (!validComponent(packageID) || !validComponent(version)) return {};
    return root_ / std::string(packageID) / "versions" / std::string(version);
}

Status RuntimePackageStore::installVerified(const RuntimePackageManifest& manifest,
                                            const std::filesystem::path& stagingDirectory,
                                            bool replaceExisting) {
    const auto validation = validateRuntimePackageManifest(manifest);
    if (!validation) return validation;
    if (!validComponent(manifest.packageID) || !validComponent(manifest.version)) {
        return Status::error(StatusCode::InvalidFormat, "invalid runtime package identity");
    }
    std::error_code ec;
    const auto stagingRoot = std::filesystem::weakly_canonical(root_ / ".staging", ec);
    if (ec) return Status::error(StatusCode::InternalError, "runtime staging root unavailable");
    const auto staged = std::filesystem::weakly_canonical(stagingDirectory, ec);
    if (ec || staged.parent_path() != stagingRoot || !std::filesystem::is_directory(staged, ec) || ec) {
        return Status::error(StatusCode::IntegrityFailure, "runtime staging directory is outside package store");
    }
    std::string manifestText;
    const auto serialization = serializeRuntimePackageManifest(manifest, manifestText);
    if (!serialization) return serialization;
    const auto manifestPath = staged / "mosaic.runtime.manifest";
    mosaic::core::AtomicFilePublisher manifestPublisher;
    auto manifestPublishStatus =
        mosaic::core::AtomicFilePublisher::prepare(manifestPath, manifestPublisher);
    if (!manifestPublishStatus) return manifestPublishStatus;
    {
        std::ofstream manifestFile(manifestPublisher.temporaryPath(),
                                   std::ios::binary | std::ios::trunc);
        if (!manifestFile || !manifestFile.write(manifestText.data(),
                                                  static_cast<std::streamsize>(manifestText.size()))) {
            return Status::error(StatusCode::InternalError, "cannot persist runtime package manifest");
        }
        manifestFile.flush();
        if (!manifestFile) {
            return Status::error(StatusCode::InternalError, "cannot flush runtime package manifest");
        }
    }
    manifestPublishStatus = manifestPublisher.commit();
    if (!manifestPublishStatus) return manifestPublishStatus;

    const auto stagedTreeStatus = validateStagedTree(staged);
    if (!stagedTreeStatus) return stagedTreeStatus;

    const auto destination = packageVersionRoot(manifest.packageID, manifest.version);
    const auto hierarchyStatus = ensureDirectoryHierarchy(root_, {manifest.packageID, "versions"});
    if (!hierarchyStatus) return hierarchyStatus;
    const bool destinationExists = std::filesystem::exists(destination, ec);
    if (ec) {
        return Status::error(StatusCode::InternalError, "cannot inspect runtime version directory");
    }
    if (destinationExists && !replaceExisting) {
        return Status::error(StatusCode::InvalidFormat, "runtime version is already installed");
    }

    std::filesystem::path replaced;
    if (destinationExists) {
        replaced = destination.string() + ".replaced-" + randomSuffix();
        std::filesystem::rename(destination, replaced, ec);
        if (ec) {
            return Status::error(StatusCode::InternalError,
                                 "cannot stage existing runtime version for replacement");
        }
    }
    std::filesystem::rename(staged, destination, ec);
    if (ec) {
        if (!replaced.empty()) {
            std::error_code rollbackError;
            std::filesystem::rename(replaced, destination, rollbackError);
        }
        return Status::error(StatusCode::InternalError, "cannot finalize verified runtime package");
    }
    if (!replaced.empty()) {
        std::filesystem::remove_all(replaced, ec);
    }
    return Status::ok();
}

Status RuntimePackageStore::writePointerAtomically(const std::filesystem::path& path,
                                                    std::string_view value) const {
    mosaic::core::AtomicFilePublisher publisher;
    auto status = mosaic::core::AtomicFilePublisher::prepare(path, publisher);
    if (!status) return status;
    {
        std::ofstream stream(publisher.temporaryPath(), std::ios::binary | std::ios::trunc);
        if (!stream || !(stream << value << '\n'))
            return Status::error(StatusCode::InternalError, "cannot write runtime activation pointer");
        stream.flush();
        if (!stream)
            return Status::error(StatusCode::InternalError, "cannot flush runtime activation pointer");
    }
    return publisher.commit();
}

std::optional<std::string> RuntimePackageStore::readPointer(
    const std::filesystem::path& path) const {
    std::ifstream stream(path, std::ios::binary);
    std::string value;
    if (!stream || !std::getline(stream, value) || !validComponent(value)) return std::nullopt;
    return value;
}

std::optional<std::string> RuntimePackageStore::activeVersion(std::string_view packageID) const {
    if (!validComponent(packageID)) return std::nullopt;
    return readPointer(root_ / std::string(packageID) / "ACTIVE");
}

std::optional<std::string> RuntimePackageStore::previousVersion(std::string_view packageID) const {
    if (!validComponent(packageID)) return std::nullopt;
    return readPointer(root_ / std::string(packageID) / "PREVIOUS");
}

Status RuntimePackageStore::manifestForVersion(std::string_view packageID,
                                               std::string_view version,
                                               RuntimePackageManifest& out) const {
    const auto versionRoot = packageVersionRoot(packageID, version);
    if (versionRoot.empty()) return Status::error(StatusCode::InvalidFormat, "invalid runtime package/version");
    std::ifstream stream(versionRoot / "mosaic.runtime.manifest", std::ios::binary);
    if (!stream) return Status::error(StatusCode::NotFound, "installed runtime manifest is missing");
    std::ostringstream buffer;
    buffer << stream.rdbuf();
    if (!stream.good() && !stream.eof()) {
        return Status::error(StatusCode::InternalError, "cannot read installed runtime manifest");
    }
    RuntimePackageManifest parsed;
    const auto status = parseRuntimePackageManifest(buffer.str(), parsed);
    if (!status) return status;
    if (parsed.packageID != packageID || parsed.version != version) {
        return Status::error(StatusCode::IntegrityFailure, "installed runtime manifest identity mismatch");
    }
    out = std::move(parsed);
    return Status::ok();
}

Status RuntimePackageStore::activeManifest(std::string_view packageID,
                                           RuntimePackageManifest& out) const {
    const auto version = activeVersion(packageID);
    if (!version) return Status::error(StatusCode::NotFound, "runtime package has no active version");
    return manifestForVersion(packageID, *version, out);
}

Status RuntimePackageStore::activate(std::string_view packageID, std::string_view version) {
    const auto versionRoot = packageVersionRoot(packageID, version);
    std::error_code ec;
    if (versionRoot.empty() || !std::filesystem::is_directory(versionRoot, ec) || ec) {
        return Status::error(StatusCode::NotFound, "runtime version is not installed");
    }
    RuntimePackageManifest manifest;
    const auto manifestStatus = manifestForVersion(packageID, version, manifest);
    if (!manifestStatus) return manifestStatus;
    const auto packageRoot = root_ / std::string(packageID);
    const auto current = activeVersion(packageID);
    if (current && *current != version) {
        const auto previousStatus = writePointerAtomically(packageRoot / "PREVIOUS", *current);
        if (!previousStatus) return previousStatus;
    }
    return writePointerAtomically(packageRoot / "ACTIVE", version);
}

Status RuntimePackageStore::rollback(std::string_view packageID) {
    const auto previous = previousVersion(packageID);
    if (!previous) return Status::error(StatusCode::NotFound, "no previous runtime version to roll back to");
    return activate(packageID, *previous);
}

}  // namespace mosaic::runtime
