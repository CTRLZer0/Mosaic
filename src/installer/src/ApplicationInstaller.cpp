/*
 * Mosaic — guest application installer.
 * Copyright (C) 2026 seregonwar and Mosaic contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/installer/ApplicationInstaller.h>

#include <mosaic/packaging/archive/AppleArchiveUnpacker.h>
#include <mosaic/process/ApplicationBundle.h>
#include <mosaic/vfs/applefs/AppleDiskUnpacker.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <ctime>
#include <fstream>
#include <map>
#include <random>
#include <span>
#include <sstream>

namespace mosaic::installer {
namespace {

namespace fs = std::filesystem;

core::Status failure(core::StatusCode code, std::string message) {
    return core::Status::error(code, message);
}

std::string toUtf8(const fs::path& path) {
    const auto text = path.u8string();
    return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

fs::path fromUtf8(std::string_view text) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}

std::string lowercase(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
        return static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    });
    return value;
}

bool hasBundleExtension(const fs::path& path) {
    return lowercase(toUtf8(path.extension())) == ".app";
}

bool readPrefix(const fs::path& file, std::span<char> bytes) {
    std::ifstream stream(file, std::ios::binary);
    if (!stream) return false;
    stream.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return static_cast<std::size_t>(stream.gcount()) == bytes.size();
}

std::string utcTimestamp() {
    const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm utc{};
#if defined(_WIN32)
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    std::array<char, 32> buffer{};
    std::strftime(buffer.data(), buffer.size(), "%Y-%m-%dT%H:%M:%SZ", &utc);
    return buffer.data();
}

std::string uniqueToken() {
    static std::atomic<std::uint32_t> counter{0};
    std::random_device device;
    std::ostringstream token;
    token << std::hex
          << std::chrono::steady_clock::now().time_since_epoch().count() << '-'
          << device() << '-' << counter.fetch_add(1);
    return token.str();
}

/// Archive extraction may reproduce read-only Unix modes; Windows refuses to
/// delete read-only files, so writable bits are restored before removal.
void removeTree(const fs::path& root) {
    std::error_code error;
    if (!fs::exists(fs::symlink_status(root, error))) return;
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, error), end;
         !error && it != end; it.increment(error)) {
        const auto status = it->symlink_status(error);
        if (error) break;
        if (!fs::is_symlink(status))
            fs::permissions(it->path(), fs::perms::owner_write, fs::perm_options::add, error);
        error.clear();
    }
    error.clear();
    fs::remove_all(root, error);
}

std::uint64_t treeSize(const fs::path& root) {
    std::uint64_t total = 0;
    std::error_code error;
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, error), end;
         !error && it != end; it.increment(error)) {
        const auto status = it->symlink_status(error);
        if (error) break;
        if (fs::is_regular_file(status)) {
            const auto size = it->file_size(error);
            if (!error) total += size;
        }
        error.clear();
    }
    return total;
}

/// Display name sanitised into one portable path component.
std::string safeComponent(std::string_view name) {
    std::string out;
    out.reserve(name.size());
    for (const unsigned char c : name) {
        if (c < 0x20 || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' ||
            c == '"' || c == '<' || c == '>' || c == '|')
            out.push_back('_');
        else
            out.push_back(static_cast<char>(c));
    }
    while (!out.empty() && (out.back() == '.' || out.back() == ' ')) out.pop_back();
    while (!out.empty() && out.front() == ' ') out.erase(out.begin());
    if (out.empty() || out == "." || out == "..") out = "Application";
    return out;
}

std::string escapeValue(std::string_view value) {
    std::string out;
    for (const char c : value) {
        if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else out.push_back(c);
    }
    return out;
}

std::string unescapeValue(std::string_view value) {
    std::string out;
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '\\' && i + 1 < value.size()) {
            const char next = value[++i];
            out.push_back(next == 'n' ? '\n' : next == 'r' ? '\r' : next);
        } else {
            out.push_back(value[i]);
        }
    }
    return out;
}

PackageFormat formatFromName(std::string_view name) {
    if (name == "xip") return PackageFormat::AppleXip;
    if (name == "pkg") return PackageFormat::AppleFlatPackage;
    if (name == "dmg") return PackageFormat::AppleDiskImage;
    if (name == "app") return PackageFormat::AppleBundle;
    return PackageFormat::Unknown;
}

std::uint32_t loadBE32(const std::uint8_t* p) {
    return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) |
           (std::uint32_t(p[2]) << 8) | std::uint32_t(p[3]);
}

void storeLE16(std::vector<std::uint8_t>& out, std::uint16_t v) {
    out.push_back(static_cast<std::uint8_t>(v & 0xff));
    out.push_back(static_cast<std::uint8_t>(v >> 8));
}

void storeLE32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>((v >> (8 * i)) & 0xff));
}

core::Status extractInto(const fs::path& source, PackageFormat format, const fs::path& staging,
                         const InstallOptions& options) {
    auto progress = [&options](std::string_view phase) {
        return [&options, phase](std::uint64_t done, std::uint64_t total) {
            if (options.progress) options.progress(phase, done, total);
        };
    };
    switch (format) {
    case PackageFormat::AppleXip:
    case PackageFormat::AppleFlatPackage: {
        packaging::archive::ExtractOptions extract;
        extract.progress = progress("extract");
        packaging::archive::ExtractReport report;
        const auto status = format == PackageFormat::AppleXip
            ? packaging::archive::AppleArchiveUnpacker::unpackXip(source, staging, extract, &report)
            : packaging::archive::AppleArchiveUnpacker::unpackPackagePayload(source, staging, extract,
                                                                             &report);
        if (!status)
            return failure(status.code == packaging::archive::ErrorCode::Unsupported
                               ? core::StatusCode::Unsupported
                               : core::StatusCode::InvalidArgument,
                           "cannot extract package: " + status.message);
        return core::Status::ok();
    }
    case PackageFormat::AppleDiskImage: {
        vfs::applefs::UnpackOptions unpack;
        unpack.progress = progress("extract");
        vfs::applefs::UnpackReport report;
        const auto status = vfs::applefs::AppleDiskUnpacker::unpack(source, staging, unpack, &report);
        if (!status)
            return failure(status.code == vfs::applefs::ErrorCode::Unsupported
                               ? core::StatusCode::Unsupported
                               : core::StatusCode::InvalidArgument,
                           "cannot extract disk image: " + status.message);
        return core::Status::ok();
    }
    case PackageFormat::AppleBundle: {
        std::error_code error;
        fs::create_directories(staging, error);
        if (error) return failure(core::StatusCode::InternalError, "cannot create staging directory");
        if (options.progress) options.progress("copy", 0, 1);
        fs::copy(source, staging / source.filename(),
                 fs::copy_options::recursive | fs::copy_options::copy_symlinks, error);
        if (error)
            return failure(core::StatusCode::InternalError,
                           "cannot copy application bundle: " + error.message());
        if (options.progress) options.progress("copy", 1, 1);
        return core::Status::ok();
    }
    case PackageFormat::Unknown:
        break;
    }
    return failure(core::StatusCode::Unsupported, "unrecognised package format");
}

}  // namespace

std::string_view packageFormatName(PackageFormat format) noexcept {
    switch (format) {
    case PackageFormat::AppleXip: return "xip";
    case PackageFormat::AppleFlatPackage: return "pkg";
    case PackageFormat::AppleDiskImage: return "dmg";
    case PackageFormat::AppleBundle: return "app";
    case PackageFormat::Unknown: break;
    }
    return "unknown";
}

core::Status detectPackageFormat(const fs::path& source, PackageFormat& format) {
    format = PackageFormat::Unknown;
    std::error_code error;
    const auto status = fs::status(source, error);
    if (error || !fs::exists(status))
        return failure(core::StatusCode::NotFound, "package does not exist: " + toUtf8(source));
    if (fs::is_directory(status)) {
        if (hasBundleExtension(source) &&
            (fs::is_regular_file(source / "Contents" / "Info.plist", error) ||
             fs::is_regular_file(source / "Info.plist", error))) {
            format = PackageFormat::AppleBundle;
            return core::Status::ok();
        }
        return failure(core::StatusCode::Unsupported, "directory is not an application bundle");
    }
    if (!fs::is_regular_file(status))
        return failure(core::StatusCode::Unsupported, "package is not a regular file");

    std::array<char, 4> magic{};
    if (readPrefix(source, magic) && std::memcmp(magic.data(), "xar!", 4) == 0) {
        bool present = false;
        auto probe = packaging::archive::AppleArchiveUnpacker::containsXarMember(source, "Content",
                                                                                present);
        if (!probe) return failure(core::StatusCode::InvalidArgument, "malformed XAR: " + probe.message);
        if (present) {
            format = PackageFormat::AppleXip;
            return core::Status::ok();
        }
        probe = packaging::archive::AppleArchiveUnpacker::containsXarMember(source, "Payload", present);
        if (!probe) return failure(core::StatusCode::InvalidArgument, "malformed XAR: " + probe.message);
        if (present) {
            format = PackageFormat::AppleFlatPackage;
            return core::Status::ok();
        }
        return failure(core::StatusCode::Unsupported,
                       "XAR archive contains neither an XIP Content nor a package Payload");
    }

    vfs::applefs::FileSystemKind kind = vfs::applefs::FileSystemKind::Unknown;
    bool udif = false;
    if (vfs::applefs::AppleDiskUnpacker::inspect(source, kind, udif) &&
        kind != vfs::applefs::FileSystemKind::Unknown) {
        format = PackageFormat::AppleDiskImage;
        return core::Status::ok();
    }
    return failure(core::StatusCode::Unsupported,
                   "unrecognised package format: " + toUtf8(source.filename()));
}

std::vector<fs::path> findApplicationBundles(const fs::path& root, std::size_t maxDepth) {
    std::vector<fs::path> bundles;
    std::error_code error;
    fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, error);
    for (const fs::recursive_directory_iterator end; !error && it != end; it.increment(error)) {
        const auto status = it->symlink_status(error);
        if (error) break;
        if (!fs::is_directory(status)) continue;
        if (hasBundleExtension(it->path())) {
            bundles.push_back(it->path());
            it.disable_recursion_pending();
            continue;
        }
        if (static_cast<std::size_t>(it.depth()) + 1 >= maxDepth) it.disable_recursion_pending();
    }
    std::sort(bundles.begin(), bundles.end());
    return bundles;
}

fs::path resolveBundleIcon(const fs::path& bundle, std::string_view iconFile) {
    std::error_code error;
    std::vector<fs::path> candidates;
    const fs::path resources = fs::is_directory(bundle / "Contents" / "Resources", error)
        ? bundle / "Contents" / "Resources" : bundle;
    if (!iconFile.empty()) {
        const auto named = fromUtf8(iconFile);
        if (named.has_parent_path() || named.filename() != named) return {};
        candidates.push_back(resources / named);
        if (lowercase(toUtf8(named.extension())) != ".icns")
            candidates.push_back(resources / fromUtf8(std::string(iconFile) + ".icns"));
    }
    candidates.push_back(resources / "AppIcon.icns");
    for (const auto& candidate : candidates)
        if (fs::is_regular_file(candidate, error)) return candidate;
    return {};
}

core::Status convertIcnsToIco(const fs::path& icns, const fs::path& ico) {
    constexpr std::uint64_t kMaxIcnsBytes = 64ull * 1024ull * 1024ull;
    std::error_code error;
    const auto size = fs::file_size(icns, error);
    if (error || size < 8 || size > kMaxIcnsBytes)
        return failure(core::StatusCode::InvalidArgument, "icon file has an invalid size");
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    {
        std::ifstream stream(icns, std::ios::binary);
        stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (static_cast<std::uint64_t>(stream.gcount()) != size)
            return failure(core::StatusCode::InternalError, "cannot read icon file");
    }
    if (std::memcmp(bytes.data(), "icns", 4) != 0)
        return failure(core::StatusCode::InvalidArgument, "file is not an Apple icon set");
    const std::uint64_t declared = std::min<std::uint64_t>(loadBE32(bytes.data() + 4), bytes.size());

    static constexpr std::array<std::uint8_t, 8> kPng{0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    struct Candidate { std::size_t offset; std::size_t length; std::uint32_t width; std::uint32_t height; };
    std::vector<Candidate> pngs;
    for (std::uint64_t offset = 8; offset + 8 <= declared;) {
        const std::uint64_t length = loadBE32(bytes.data() + offset + 4);
        if (length < 8 || length > declared - offset) break;
        const auto* data = bytes.data() + offset + 8;
        const std::size_t dataLength = static_cast<std::size_t>(length - 8);
        if (dataLength >= 24 && std::memcmp(data, kPng.data(), kPng.size()) == 0 &&
            std::memcmp(data + 12, "IHDR", 4) == 0) {
            pngs.push_back({static_cast<std::size_t>(offset + 8), dataLength,
                            loadBE32(data + 16), loadBE32(data + 20)});
        }
        offset += length;
    }
    if (pngs.empty())
        return failure(core::StatusCode::Unsupported, "icon set carries no PNG representation");

    // Windows shells render 256px best; prefer the smallest image >= 256,
    // otherwise the largest available one.
    const auto best = std::min_element(pngs.begin(), pngs.end(), [](const Candidate& a, const Candidate& b) {
        const bool aBig = a.width >= 256;
        const bool bBig = b.width >= 256;
        if (aBig != bBig) return aBig;
        return aBig ? a.width < b.width : a.width > b.width;
    });

    std::vector<std::uint8_t> out;
    out.reserve(22 + best->length);
    storeLE16(out, 0);  // reserved
    storeLE16(out, 1);  // icon
    storeLE16(out, 1);  // one image
    out.push_back(static_cast<std::uint8_t>(best->width >= 256 ? 0 : best->width));
    out.push_back(static_cast<std::uint8_t>(best->height >= 256 ? 0 : best->height));
    out.push_back(0);  // palette
    out.push_back(0);  // reserved
    storeLE16(out, 1);   // planes
    storeLE16(out, 32);  // bpp
    storeLE32(out, static_cast<std::uint32_t>(best->length));
    storeLE32(out, 22);
    out.insert(out.end(), bytes.begin() + static_cast<std::ptrdiff_t>(best->offset),
               bytes.begin() + static_cast<std::ptrdiff_t>(best->offset + best->length));

    fs::create_directories(ico.parent_path(), error);
    const auto temporary = fs::path(ico).concat(".tmp");
    {
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        stream.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
        if (!stream) return failure(core::StatusCode::InternalError, "cannot write icon");
    }
    fs::rename(temporary, ico, error);
    if (error) return failure(core::StatusCode::InternalError, "cannot publish icon: " + error.message());
    return core::Status::ok();
}

ApplicationLibrary::ApplicationLibrary(fs::path root) : root_(std::move(root)) {}

fs::path ApplicationLibrary::applicationsDirectory() const { return root_ / "Applications"; }
fs::path ApplicationLibrary::receiptsDirectory() const { return root_ / "Receipts"; }
fs::path ApplicationLibrary::iconsDirectory() const { return root_ / "Icons"; }
fs::path ApplicationLibrary::stagingDirectory() const { return root_ / "Staging"; }

bool ApplicationLibrary::validBundleIdentifier(std::string_view identifier) noexcept {
    if (identifier.empty() || identifier.size() > 255 || identifier.front() == '.' ||
        identifier.back() == '.')
        return false;
    for (const unsigned char c : identifier) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                        c == '.' || c == '-' || c == '_';
        if (!ok) return false;
    }
    return identifier.find("..") == std::string_view::npos;
}

std::string ApplicationLibrary::serializeReceipt(const InstallReceipt& receipt) {
    std::ostringstream out;
    out << "format=mosaic-install-receipt-1\n"
        << "bundleIdentifier=" << escapeValue(receipt.bundleIdentifier) << '\n'
        << "displayName=" << escapeValue(receipt.displayName) << '\n'
        << "version=" << escapeValue(receipt.version) << '\n'
        << "executableName=" << escapeValue(receipt.executableName) << '\n'
        << "bundlePath=" << escapeValue(toUtf8(receipt.bundlePath)) << '\n'
        << "iconPath=" << escapeValue(toUtf8(receipt.iconPath)) << '\n'
        << "sourcePackage=" << escapeValue(receipt.sourcePackage) << '\n'
        << "sourceFormat=" << packageFormatName(receipt.sourceFormat) << '\n'
        << "installedBytes=" << receipt.installedBytes << '\n'
        << "installedAt=" << escapeValue(receipt.installedAt) << '\n';
    return out.str();
}

core::Status ApplicationLibrary::parseReceipt(std::string_view text, InstallReceipt& receipt) {
    receipt = {};
    std::map<std::string, std::string, std::less<>> values;
    while (!text.empty()) {
        const auto newline = text.find('\n');
        auto line = text.substr(0, newline);
        text = newline == std::string_view::npos ? std::string_view{} : text.substr(newline + 1);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        const auto equals = line.find('=');
        if (equals == std::string_view::npos) continue;
        values.emplace(std::string(line.substr(0, equals)), unescapeValue(line.substr(equals + 1)));
    }
    if (values["format"] != "mosaic-install-receipt-1")
        return failure(core::StatusCode::InvalidArgument, "unknown receipt format");
    receipt.bundleIdentifier = values["bundleIdentifier"];
    if (!validBundleIdentifier(receipt.bundleIdentifier))
        return failure(core::StatusCode::InvalidArgument, "receipt has an invalid bundle identifier");
    receipt.displayName = values["displayName"];
    receipt.version = values["version"];
    receipt.executableName = values["executableName"];
    receipt.bundlePath = fromUtf8(values["bundlePath"]);
    receipt.iconPath = fromUtf8(values["iconPath"]);
    receipt.sourcePackage = values["sourcePackage"];
    receipt.sourceFormat = formatFromName(values["sourceFormat"]);
    receipt.installedAt = values["installedAt"];
    try {
        receipt.installedBytes = values["installedBytes"].empty() ? 0 : std::stoull(values["installedBytes"]);
    } catch (...) {
        return failure(core::StatusCode::InvalidArgument, "receipt has an invalid size");
    }
    if (receipt.bundlePath.empty())
        return failure(core::StatusCode::InvalidArgument, "receipt has no bundle path");
    return core::Status::ok();
}

core::Status ApplicationLibrary::list(std::vector<InstallReceipt>& receipts) const {
    receipts.clear();
    std::error_code error;
    if (!fs::is_directory(receiptsDirectory(), error)) return core::Status::ok();
    for (const auto& entry : fs::directory_iterator(receiptsDirectory(), error)) {
        if (entry.path().extension() != ".receipt") continue;
        std::ifstream stream(entry.path(), std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
        InstallReceipt receipt;
        if (parseReceipt(text, receipt)) receipts.push_back(std::move(receipt));
    }
    std::sort(receipts.begin(), receipts.end(), [](const auto& a, const auto& b) {
        return a.displayName < b.displayName;
    });
    return core::Status::ok();
}

core::Status ApplicationLibrary::find(std::string_view bundleIdentifier, InstallReceipt& receipt) const {
    if (!validBundleIdentifier(bundleIdentifier))
        return failure(core::StatusCode::InvalidArgument, "invalid bundle identifier");
    const auto path = receiptsDirectory() / fromUtf8(std::string(bundleIdentifier) + ".receipt");
    std::ifstream stream(path, std::ios::binary);
    if (!stream)
        return failure(core::StatusCode::NotFound,
                       "application is not installed: " + std::string(bundleIdentifier));
    const std::string text((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    return parseReceipt(text, receipt);
}

core::Status ApplicationLibrary::uninstall(std::string_view bundleIdentifier, InstallReceipt& removed) const {
    auto status = find(bundleIdentifier, removed);
    if (!status) return status;
    // Only delete paths the library owns, even if a receipt was tampered with.
    const auto applications = fs::weakly_canonical(applicationsDirectory());
    const auto bundle = fs::weakly_canonical(removed.bundlePath);
    if (bundle.parent_path() != applications || !hasBundleExtension(bundle))
        return failure(core::StatusCode::IntegrityFailure,
                       "receipt points outside the Mosaic application library");
    removeTree(bundle);
    std::error_code error;
    if (!removed.iconPath.empty() &&
        fs::weakly_canonical(removed.iconPath).parent_path() == fs::weakly_canonical(iconsDirectory()))
        fs::remove(removed.iconPath, error);
    fs::remove(receiptsDirectory() / fromUtf8(removed.bundleIdentifier + ".receipt"), error);
    if (fs::exists(bundle, error))
        return failure(core::StatusCode::InternalError, "application bundle could not be fully removed");
    return core::Status::ok();
}

core::Status ApplicationLibrary::install(const fs::path& sourceIn, const InstallOptions& options,
                                         std::vector<InstallReceipt>& installed) const {
    installed.clear();
    std::error_code error;
    const auto source = fs::absolute(sourceIn, error).lexically_normal();
    PackageFormat format = PackageFormat::Unknown;
    auto status = detectPackageFormat(source, format);
    if (!status) return status;

    for (const auto& directory : {applicationsDirectory(), receiptsDirectory(), iconsDirectory(),
                                  stagingDirectory()}) {
        fs::create_directories(directory, error);
        if (error)
            return failure(core::StatusCode::InternalError,
                           "cannot create library directory: " + toUtf8(directory));
    }
    const auto staging = stagingDirectory() / uniqueToken();
    struct StagingGuard {
        fs::path path;
        ~StagingGuard() { removeTree(path); }
    } guard{staging};

    status = extractInto(source, format, staging, options);
    if (!status) return status;

    const auto bundles = findApplicationBundles(staging);
    if (bundles.empty())
        return failure(core::StatusCode::NotFound, "package contains no application bundle");

    process::ApplicationBundle inspector;
    for (const auto& bundle : bundles) {
        process::ApplicationInfo info;
        status = inspector.inspect(toUtf8(bundle), info);
        if (!status)
            return failure(status.code, "invalid application " + toUtf8(bundle.filename()) + ": " +
                                            status.message);
        if (!validBundleIdentifier(info.bundleIdentifier))
            return failure(core::StatusCode::InvalidArgument,
                           "application has an unsafe bundle identifier: " + info.bundleIdentifier);

        InstallReceipt previous;
        const bool alreadyInstalled = static_cast<bool>(find(info.bundleIdentifier, previous));
        if (alreadyInstalled && !options.replaceExisting)
            return failure(core::StatusCode::InvalidArgument,
                           info.bundleIdentifier + " is already installed");

        auto target = applicationsDirectory() / fromUtf8(safeComponent(toUtf8(bundle.filename())));
        if (alreadyInstalled) {
            InstallReceipt discarded;
            status = uninstall(info.bundleIdentifier, discarded);
            if (!status) return status;
        }
        if (fs::exists(fs::symlink_status(target, error))) {
            target = applicationsDirectory() /
                     fromUtf8(safeComponent(toUtf8(bundle.stem())) + " (" + info.bundleIdentifier + ").app");
            if (fs::exists(fs::symlink_status(target, error)))
                return failure(core::StatusCode::InvalidArgument,
                               "an unrelated bundle already occupies " + toUtf8(target));
        }

        if (options.progress) options.progress("publish", 0, 1);
        fs::rename(bundle, target, error);
        if (error)
            return failure(core::StatusCode::InternalError,
                           "cannot publish " + toUtf8(target) + ": " + error.message());
        if (options.progress) options.progress("publish", 1, 1);

        InstallReceipt receipt;
        receipt.bundleIdentifier = info.bundleIdentifier;
        receipt.displayName = info.displayName.empty() ? toUtf8(target.stem()) : info.displayName;
        receipt.version = info.version;
        receipt.executableName = info.executableName;
        receipt.bundlePath = target;
        receipt.sourcePackage = toUtf8(source);
        receipt.sourceFormat = format;
        receipt.installedAt = utcTimestamp();
        receipt.installedBytes = treeSize(target);
        if (const auto icns = resolveBundleIcon(target, info.iconFile); !icns.empty()) {
            const auto ico = iconsDirectory() / fromUtf8(info.bundleIdentifier + ".ico");
            if (convertIcnsToIco(icns, ico)) receipt.iconPath = ico;
        }

        const auto receiptPath = receiptsDirectory() / fromUtf8(info.bundleIdentifier + ".receipt");
        const auto temporary = fs::path(receiptPath).concat(".tmp");
        {
            std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
            stream << serializeReceipt(receipt);
            if (!stream) return failure(core::StatusCode::InternalError, "cannot write install receipt");
        }
        fs::rename(temporary, receiptPath, error);
        if (error) return failure(core::StatusCode::InternalError, "cannot publish install receipt");
        installed.push_back(std::move(receipt));
    }
    return core::Status::ok();
}

}  // namespace mosaic::installer
