/*
 * Mosaic — guest application installer.
 * Copyright (C) 2026 seregonwar and Mosaic contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: host-neutral installation of foreign application packages.
 *
 * Recognises distribution formats of other platforms (Apple XIP, flat
 * installer packages, UDIF/raw disk images and plain .app bundles), extracts
 * them with Mosaic's own hostile-input-safe unpackers, and publishes each
 * contained application bundle into a per-user Mosaic application library
 * with a receipt. Host shell integration (Start menu, file associations,
 * uninstall entries) is layered on top by host frontends and never lives here.
 *
 * Changelog:
 *   2026-12-13: Initial installer, receipts and package format detection.
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/core/Status.h>

namespace mosaic::installer {

enum class PackageFormat {
    Unknown,
    AppleXip,          ///< Signed XAR with a pbzx `Content` member (Xcode).
    AppleFlatPackage,  ///< XAR installer package with a `Payload` member.
    AppleDiskImage,    ///< UDIF .dmg or raw HFS+/HFSX/APFS image.
    AppleBundle,       ///< Already-unpacked `<Name>.app` directory.
};

[[nodiscard]] std::string_view packageFormatName(PackageFormat format) noexcept;

/// Classifies by content, never by extension alone, so renamed downloads
/// still install and mislabeled files are rejected before extraction.
[[nodiscard]] core::Status detectPackageFormat(const std::filesystem::path& source,
                                               PackageFormat& format);

/// One installed application as recorded in the Mosaic library.
struct InstallReceipt {
    std::string bundleIdentifier;
    std::string displayName;
    std::string version;
    std::string executableName;
    std::filesystem::path bundlePath;   ///< Installed `<library>/Applications/<Name>.app`.
    std::filesystem::path iconPath;     ///< Optional host icon (.ico), may be empty.
    std::string sourcePackage;          ///< Original file the user installed from.
    PackageFormat sourceFormat = PackageFormat::Unknown;
    std::uint64_t installedBytes = 0;
    std::string installedAt;            ///< UTC ISO-8601.
};

struct InstallOptions {
    /// Replace an already installed bundle with the same identifier.
    bool replaceExisting = true;
    /// Stage-relative progress for the extraction phase (0..total bytes).
    std::function<void(std::string_view phase, std::uint64_t done, std::uint64_t total)> progress;
};

/// Per-user library layout:
///   <root>/Applications/<Display Name>.app
///   <root>/Receipts/<bundle-id>.receipt
///   <root>/Icons/<bundle-id>.ico
///   <root>/Staging/<unique>/   (transient, removed after every install)
class ApplicationLibrary {
public:
    explicit ApplicationLibrary(std::filesystem::path root);

    [[nodiscard]] const std::filesystem::path& root() const noexcept { return root_; }
    [[nodiscard]] std::filesystem::path applicationsDirectory() const;
    [[nodiscard]] std::filesystem::path receiptsDirectory() const;
    [[nodiscard]] std::filesystem::path iconsDirectory() const;
    [[nodiscard]] std::filesystem::path stagingDirectory() const;

    /// Installs every application bundle found in `source`. Partial results
    /// are never published: a bundle is moved into Applications only after
    /// it has been fully extracted and its Info.plist validated.
    [[nodiscard]] core::Status install(const std::filesystem::path& source,
                                       const InstallOptions& options,
                                       std::vector<InstallReceipt>& installed) const;

    [[nodiscard]] core::Status list(std::vector<InstallReceipt>& receipts) const;
    [[nodiscard]] core::Status find(std::string_view bundleIdentifier,
                                    InstallReceipt& receipt) const;
    /// Removes the bundle, icon and receipt. Container data is preserved.
    [[nodiscard]] core::Status uninstall(std::string_view bundleIdentifier,
                                         InstallReceipt& removed) const;

    /// Receipt (de)serialisation, exposed for tests and host frontends.
    [[nodiscard]] static std::string serializeReceipt(const InstallReceipt& receipt);
    [[nodiscard]] static core::Status parseReceipt(std::string_view text,
                                                   InstallReceipt& receipt);
    /// Identifier safe to use as a file name / registry key component.
    [[nodiscard]] static bool validBundleIdentifier(std::string_view identifier) noexcept;

private:
    std::filesystem::path root_;
};

/// Locates `.app` directories below `root` without descending into bundles,
/// so frameworks and helper apps nested inside an application are skipped.
[[nodiscard]] std::vector<std::filesystem::path> findApplicationBundles(
    const std::filesystem::path& root, std::size_t maxDepth = 6);

/// Converts the best PNG representation of an Apple .icns file into a
/// single-image PNG-compressed .ico. Returns Unsupported when the .icns only
/// carries legacy RLE/JPEG2000 representations.
[[nodiscard]] core::Status convertIcnsToIco(const std::filesystem::path& icns,
                                            const std::filesystem::path& ico);

/// Resolves CFBundleIconFile (extension optional) inside a macOS bundle.
[[nodiscard]] std::filesystem::path resolveBundleIcon(const std::filesystem::path& bundle,
                                                      std::string_view iconFile);

}  // namespace mosaic::installer
