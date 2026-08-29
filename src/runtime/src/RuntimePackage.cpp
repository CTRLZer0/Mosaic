/*
 * Mosaic — updateable runtime package implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Dependency-free manifest parser, serializer and compatibility validation.
 * Changelog:
 * - 2026-08-29: add canonical manifest serialization and 64-bit artifact sizes.
 * - 2026-08-29: initial implementation.
 */
#include <mosaic/runtime/RuntimePackage.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <sstream>

namespace mosaic::runtime {
namespace {

std::string trim(std::string_view value) {
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front()))) value.remove_prefix(1);
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back()))) value.remove_suffix(1);
    return std::string(value);
}

bool safeToken(std::string_view value) {
    if (value.empty()) return false;
    for (unsigned char c : value) {
        if (!(std::isalnum(c) || c == '.' || c == '_' || c == '-')) return false;
    }
    return true;
}

bool isHex64(std::string_view value) {
    if (value.size() != 64) return false;
    return std::all_of(value.begin(), value.end(), [](unsigned char c) {
        return std::isxdigit(c) != 0;
    });
}

std::vector<std::string> split(std::string_view value, char delimiter) {
    std::vector<std::string> result;
    while (true) {
        const size_t at = value.find(delimiter);
        result.push_back(trim(value.substr(0, at)));
        if (at == std::string_view::npos) break;
        value.remove_prefix(at + 1);
    }
    return result;
}

std::optional<RuntimePackageKind> packageKind(std::string_view value) {
    if (value == "node") return RuntimePackageKind::NodeJS;
    if (value == "python") return RuntimePackageKind::Python;
    if (value == "bun") return RuntimePackageKind::Bun;
    if (value == "curl") return RuntimePackageKind::Curl;
    if (value == "custom") return RuntimePackageKind::Custom;
    return std::nullopt;
}

std::string_view packageKindName(RuntimePackageKind kind) {
    switch (kind) {
        case RuntimePackageKind::NodeJS: return "node";
        case RuntimePackageKind::Python: return "python";
        case RuntimePackageKind::Bun: return "bun";
        case RuntimePackageKind::Curl: return "curl";
        case RuntimePackageKind::Custom: return "custom";
    }
    return "custom";
}

std::optional<RuntimeUpdateChannel> updateChannel(std::string_view value) {
    if (value == "stable") return RuntimeUpdateChannel::Stable;
    if (value == "lts") return RuntimeUpdateChannel::LTS;
    if (value == "preview") return RuntimeUpdateChannel::Preview;
    return std::nullopt;
}

std::string_view updateChannelName(RuntimeUpdateChannel channel) {
    switch (channel) {
        case RuntimeUpdateChannel::Stable: return "stable";
        case RuntimeUpdateChannel::LTS: return "lts";
        case RuntimeUpdateChannel::Preview: return "preview";
    }
    return "stable";
}

template <typename Integer>
bool parseUnsigned(std::string_view text, Integer& out) {
    const auto* first = text.data();
    const auto* last = first + text.size();
    const auto parsed = std::from_chars(first, last, out);
    return parsed.ec == std::errc{} && parsed.ptr == last;
}

std::vector<int> numericVersion(std::string_view value, bool& prerelease) {
    prerelease = value.find('-') != std::string_view::npos;
    const auto dash = value.find('-');
    if (dash != std::string_view::npos) value = value.substr(0, dash);
    std::vector<int> parts;
    for (const auto& token : split(value, '.')) {
        int part = 0;
        const auto parsed = std::from_chars(token.data(), token.data() + token.size(), part);
        if (parsed.ec != std::errc{} || parsed.ptr != token.data() + token.size()) return {};
        parts.push_back(part);
    }
    return parts;
}

}  // namespace

core::Status parseRuntimePackageManifest(std::string_view text,
                                         RuntimePackageManifest& out) {
    RuntimePackageManifest parsed;
    RuntimePackageArtifact artifact;
    bool inArtifact = false;
    std::istringstream stream(std::string{text});
    std::string line;
    while (std::getline(stream, line)) {
        auto current = trim(line);
        if (current.empty() || current[0] == '#') continue;
        if (current == "[[artifact]]") {
            if (inArtifact) parsed.artifacts.push_back(std::move(artifact));
            artifact = RuntimePackageArtifact{};
            inArtifact = true;
            continue;
        }
        const auto equals = current.find('=');
        if (equals == std::string::npos) {
            return core::Status::error(core::StatusCode::InvalidFormat, "runtime manifest line has no '='");
        }
        const std::string key = trim(std::string_view(current).substr(0, equals));
        const std::string value = trim(std::string_view(current).substr(equals + 1));
        if (inArtifact) {
            if (key == "platform") artifact.platform = value;
            else if (key == "arch") artifact.architecture = value;
            else if (key == "url") artifact.url = value;
            else if (key == "sha256") artifact.sha256 = value;
            else if (key == "entry") artifact.entryLibrary = value;
            else if (key == "symbol") artifact.providerSymbol = value;
            else if (key == "size") {
                if (!parseUnsigned(value, artifact.size)) {
                    return core::Status::error(core::StatusCode::InvalidFormat, "invalid artifact size");
                }
            }
            continue;
        }
        if (key == "schema") {
            if (!parseUnsigned(value, parsed.schemaVersion)) return core::Status::error(core::StatusCode::InvalidFormat, "invalid manifest schema");
        } else if (key == "id") parsed.packageID = value;
        else if (key == "kind") {
            const auto kind = packageKind(value);
            if (!kind) return core::Status::error(core::StatusCode::InvalidFormat, "invalid runtime kind");
            parsed.kind = *kind;
        } else if (key == "channel") {
            const auto channel = updateChannel(value);
            if (!channel) return core::Status::error(core::StatusCode::InvalidFormat, "invalid update channel");
            parsed.channel = *channel;
        } else if (key == "version") parsed.version = value;
        else if (key == "provider_abi") {
            if (!parseUnsigned(value, parsed.providerABIVersion)) return core::Status::error(core::StatusCode::InvalidFormat, "invalid provider ABI");
        } else if (key == "minimum_mosaic_abi") {
            if (!parseUnsigned(value, parsed.minimumMosaicABI)) return core::Status::error(core::StatusCode::InvalidFormat, "invalid minimum Mosaic ABI");
        } else if (key == "commands") parsed.commands = split(value, ',');
    }
    if (inArtifact) parsed.artifacts.push_back(std::move(artifact));
    const auto status = validateRuntimePackageManifest(parsed);
    if (!status) return status;
    out = std::move(parsed);
    return core::Status::ok();
}

core::Status serializeRuntimePackageManifest(const RuntimePackageManifest& manifest,
                                              std::string& out) {
    const auto status = validateRuntimePackageManifest(manifest);
    if (!status) return status;
    std::ostringstream stream;
    stream << "schema=" << manifest.schemaVersion << '\n'
           << "id=" << manifest.packageID << '\n'
           << "kind=" << packageKindName(manifest.kind) << '\n'
           << "channel=" << updateChannelName(manifest.channel) << '\n'
           << "version=" << manifest.version << '\n'
           << "provider_abi=" << manifest.providerABIVersion << '\n'
           << "minimum_mosaic_abi=" << manifest.minimumMosaicABI << '\n'
           << "commands=";
    for (size_t index = 0; index < manifest.commands.size(); ++index) {
        if (index != 0) stream << ',';
        stream << manifest.commands[index];
    }
    stream << '\n';
    for (const auto& artifact : manifest.artifacts) {
        stream << "[[artifact]]\n"
               << "platform=" << artifact.platform << '\n'
               << "arch=" << artifact.architecture << '\n'
               << "url=" << artifact.url << '\n'
               << "sha256=" << artifact.sha256 << '\n'
               << "entry=" << artifact.entryLibrary << '\n'
               << "symbol=" << artifact.providerSymbol << '\n'
               << "size=" << artifact.size << '\n';
    }
    out = stream.str();
    return core::Status::ok();
}

int compareRuntimeVersions(std::string_view lhs, std::string_view rhs) {
    bool lhsPre = false, rhsPre = false;
    auto left = numericVersion(lhs, lhsPre);
    auto right = numericVersion(rhs, rhsPre);
    if (left.empty() || right.empty()) return lhs.compare(rhs) < 0 ? -1 : (lhs == rhs ? 0 : 1);
    left.resize(std::max(left.size(), right.size()), 0);
    right.resize(left.size(), 0);
    if (left < right) return -1;
    if (left > right) return 1;
    if (lhsPre != rhsPre) return lhsPre ? -1 : 1;
    return 0;
}

std::optional<RuntimePackageArtifact> selectRuntimeArtifact(
    const RuntimePackageManifest& manifest,
    std::string_view platform,
    std::string_view architecture) {
    for (const auto& artifact : manifest.artifacts) {
        if (artifact.platform == platform && artifact.architecture == architecture) return artifact;
    }
    return std::nullopt;
}

core::Status validateRuntimePackageManifest(const RuntimePackageManifest& manifest,
                                             uint32_t mosaicABI) {
    if (manifest.schemaVersion != 1 || manifest.providerABIVersion != 1) {
        return core::Status::error(core::StatusCode::Unsupported, "unsupported runtime package/provider ABI");
    }
    if (manifest.minimumMosaicABI > mosaicABI) {
        return core::Status::error(core::StatusCode::Unsupported, "runtime package requires newer Mosaic ABI");
    }
    if (!safeToken(manifest.packageID) || manifest.version.empty() || manifest.commands.empty()) {
        return core::Status::error(core::StatusCode::InvalidFormat, "runtime package identity is incomplete");
    }
    for (const auto& command : manifest.commands) {
        if (!safeToken(command)) return core::Status::error(core::StatusCode::InvalidFormat, "invalid runtime command name");
    }
    if (manifest.artifacts.empty()) {
        return core::Status::error(core::StatusCode::InvalidFormat, "runtime package has no artifacts");
    }
    for (const auto& artifact : manifest.artifacts) {
        if (!safeToken(artifact.platform) || !safeToken(artifact.architecture) ||
            artifact.url.rfind("https://", 0) != 0 || !isHex64(artifact.sha256) ||
            artifact.entryLibrary.empty() || artifact.entryLibrary.front() == '/' ||
            artifact.entryLibrary.find("..") != std::string::npos ||
            !safeToken(artifact.providerSymbol) || artifact.size == 0) {
            return core::Status::error(core::StatusCode::InvalidFormat, "invalid runtime package artifact");
        }
    }
    return core::Status::ok();
}

}  // namespace mosaic::runtime
