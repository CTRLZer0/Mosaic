/*
 * Mosaic — updateable runtime/toolchain package implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Dependency-free manifest parser, serializer and compatibility validation.
 * Changelog:
 * - 2026-08-29: add compatibility-pack payloads without changing legacy provider manifests.
 * - 2026-08-29: add bounded display name/summary catalog metadata.
 * - 2026-08-29: add profile-aware package audience metadata.
 * - 2026-08-29: allow '+' in command tokens such as clang++.
 * - 2026-08-29: add categories, dependency IDs, bootstrap and auto-update policy.
 * - 2026-08-29: add canonical manifest serialization and 64-bit artifact sizes.
 */
#include <mosaic/runtime/RuntimePackage.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <sstream>
#include <unordered_set>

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
        if (!(std::isalnum(c) || c == '.' || c == '_' || c == '-' || c == '+')) return false;
    }
    return true;
}

bool safeDisplayText(std::string_view value, size_t limit) {
    if (value.size() > limit) return false;
    return value.find('\0') == std::string_view::npos &&
           value.find('\n') == std::string_view::npos &&
           value.find('\r') == std::string_view::npos;
}

bool isHex64(std::string_view value) {
    return value.size() == 64 && std::all_of(value.begin(), value.end(), [](unsigned char c) {
        return std::isxdigit(c) != 0;
    });
}

std::vector<std::string> split(std::string_view value, char delimiter) {
    std::vector<std::string> result;
    if (value.empty()) return result;
    while (true) {
        const size_t at = value.find(delimiter);
        const std::string item = trim(value.substr(0, at));
        if (!item.empty()) result.push_back(item);
        if (at == std::string_view::npos) break;
        value.remove_prefix(at + 1);
    }
    return result;
}

bool parseBool(std::string_view value, bool& out) {
    if (value == "true" || value == "1" || value == "yes") { out = true; return true; }
    if (value == "false" || value == "0" || value == "no") { out = false; return true; }
    return false;
}

std::optional<RuntimePackageKind> packageKind(std::string_view value) {
    if (value == "node") return RuntimePackageKind::NodeJS;
    if (value == "python") return RuntimePackageKind::Python;
    if (value == "bun") return RuntimePackageKind::Bun;
    if (value == "curl") return RuntimePackageKind::Curl;
    if (value == "clang") return RuntimePackageKind::Clang;
    if (value == "rustup") return RuntimePackageKind::Rustup;
    if (value == "tool") return RuntimePackageKind::GenericTool;
    if (value == "custom") return RuntimePackageKind::Custom;
    return std::nullopt;
}

std::string_view packageKindName(RuntimePackageKind kind) {
    switch (kind) {
        case RuntimePackageKind::NodeJS: return "node";
        case RuntimePackageKind::Python: return "python";
        case RuntimePackageKind::Bun: return "bun";
        case RuntimePackageKind::Curl: return "curl";
        case RuntimePackageKind::Clang: return "clang";
        case RuntimePackageKind::Rustup: return "rustup";
        case RuntimePackageKind::GenericTool: return "tool";
        case RuntimePackageKind::Custom: return "custom";
    }
    return "custom";
}

std::optional<RuntimePackageCategory> packageCategory(std::string_view value) {
    if (value == "runtime") return RuntimePackageCategory::Runtime;
    if (value == "compiler") return RuntimePackageCategory::Compiler;
    if (value == "toolchain") return RuntimePackageCategory::Toolchain;
    if (value == "package-manager") return RuntimePackageCategory::PackageManager;
    if (value == "utility") return RuntimePackageCategory::Utility;
    if (value == "sdk") return RuntimePackageCategory::SDK;
    return std::nullopt;
}

std::string_view packageCategoryName(RuntimePackageCategory value) {
    switch (value) {
        case RuntimePackageCategory::Runtime: return "runtime";
        case RuntimePackageCategory::Compiler: return "compiler";
        case RuntimePackageCategory::Toolchain: return "toolchain";
        case RuntimePackageCategory::PackageManager: return "package-manager";
        case RuntimePackageCategory::Utility: return "utility";
        case RuntimePackageCategory::SDK: return "sdk";
    }
    return "runtime";
}

std::optional<RuntimePackagePayload> packagePayload(std::string_view value) {
    if (value == "provider") return RuntimePackagePayload::NativeProvider;
    if (value == "compatibility-pack") return RuntimePackagePayload::CompatibilityPack;
    return std::nullopt;
}

std::string_view packagePayloadName(RuntimePackagePayload value) {
    switch (value) {
        case RuntimePackagePayload::NativeProvider: return "provider";
        case RuntimePackagePayload::CompatibilityPack: return "compatibility-pack";
    }
    return "provider";
}

std::optional<RuntimePackageAudience> packageAudience(std::string_view value) {
    if (value == "all") return RuntimePackageAudience::All;
    if (value == "developer") return RuntimePackageAudience::Developer;
    if (value == "end-user") return RuntimePackageAudience::EndUser;
    return std::nullopt;
}

std::string_view packageAudienceName(RuntimePackageAudience value) {
    switch (value) {
        case RuntimePackageAudience::All: return "all";
        case RuntimePackageAudience::Developer: return "developer";
        case RuntimePackageAudience::EndUser: return "end-user";
    }
    return "all";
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
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), out);
    return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size();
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

bool supportPackEntry(std::string_view entry) {
    constexpr std::string_view suffix = ".mosaicpack";
    return entry.size() > suffix.size() && entry.ends_with(suffix);
}

}  // namespace

core::Status parseRuntimePackageManifest(std::string_view text, RuntimePackageManifest& out) {
    RuntimePackageManifest parsed;
    RuntimePackageArtifact artifact;
    bool inArtifact = false;
    std::istringstream stream(std::string{text});
    std::string line;
    while (std::getline(stream, line)) {
        const std::string current = trim(line);
        if (current.empty() || current[0] == '#') continue;
        if (current == "[[artifact]]") {
            if (inArtifact) parsed.artifacts.push_back(std::move(artifact));
            artifact = RuntimePackageArtifact{};
            inArtifact = true;
            continue;
        }
        const auto equals = current.find('=');
        if (equals == std::string::npos) return core::Status::error(core::StatusCode::InvalidFormat, "package manifest line has no '='");
        const std::string key = trim(std::string_view(current).substr(0, equals));
        const std::string value = trim(std::string_view(current).substr(equals + 1));
        if (inArtifact) {
            if (key == "platform") artifact.platform = value;
            else if (key == "arch") artifact.architecture = value;
            else if (key == "url") artifact.url = value;
            else if (key == "sha256") artifact.sha256 = value;
            else if (key == "entry") artifact.entryLibrary = value;
            else if (key == "symbol") artifact.providerSymbol = value;
            else if (key == "size" && !parseUnsigned(value, artifact.size))
                return core::Status::error(core::StatusCode::InvalidFormat, "invalid artifact size");
            continue;
        }
        if (key == "schema") {
            if (!parseUnsigned(value, parsed.schemaVersion)) return core::Status::error(core::StatusCode::InvalidFormat, "invalid manifest schema");
        } else if (key == "id") parsed.packageID = value;
        else if (key == "name") parsed.displayName = value;
        else if (key == "summary") parsed.summary = value;
        else if (key == "kind") {
            const auto kind = packageKind(value);
            if (!kind) return core::Status::error(core::StatusCode::InvalidFormat, "invalid package kind");
            parsed.kind = *kind;
        } else if (key == "category") {
            const auto category = packageCategory(value);
            if (!category) return core::Status::error(core::StatusCode::InvalidFormat, "invalid package category");
            parsed.category = *category;
        } else if (key == "payload") {
            const auto payload = packagePayload(value);
            if (!payload) return core::Status::error(core::StatusCode::InvalidFormat, "invalid package payload");
            parsed.payload = *payload;
        } else if (key == "audience") {
            const auto audience = packageAudience(value);
            if (!audience) return core::Status::error(core::StatusCode::InvalidFormat, "invalid package audience");
            parsed.audience = *audience;
        } else if (key == "channel") {
            const auto channel = updateChannel(value);
            if (!channel) return core::Status::error(core::StatusCode::InvalidFormat, "invalid update channel");
            parsed.channel = *channel;
        } else if (key == "version") parsed.version = value;
        else if (key == "provider_abi") {
            if (!parseUnsigned(value, parsed.providerABIVersion)) return core::Status::error(core::StatusCode::InvalidFormat, "invalid provider ABI");
        } else if (key == "minimum_mosaic_abi") {
            if (!parseUnsigned(value, parsed.minimumMosaicABI)) return core::Status::error(core::StatusCode::InvalidFormat, "invalid minimum Mosaic ABI");
        } else if (key == "bootstrap") {
            if (!parseBool(value, parsed.bootstrapRequired)) return core::Status::error(core::StatusCode::InvalidFormat, "invalid bootstrap flag");
        } else if (key == "auto_update") {
            if (!parseBool(value, parsed.autoUpdate)) return core::Status::error(core::StatusCode::InvalidFormat, "invalid auto-update flag");
        } else if (key == "depends") parsed.dependencies = split(value, ',');
        else if (key == "commands") parsed.commands = split(value, ',');
    }
    if (inArtifact) parsed.artifacts.push_back(std::move(artifact));
    const auto status = validateRuntimePackageManifest(parsed);
    if (!status) return status;
    out = std::move(parsed);
    return core::Status::ok();
}

core::Status serializeRuntimePackageManifest(const RuntimePackageManifest& manifest, std::string& out) {
    const auto status = validateRuntimePackageManifest(manifest);
    if (!status) return status;
    std::ostringstream stream;
    stream << "schema=" << manifest.schemaVersion << '\n'
           << "id=" << manifest.packageID << '\n';
    if (!manifest.displayName.empty()) stream << "name=" << manifest.displayName << '\n';
    if (!manifest.summary.empty()) stream << "summary=" << manifest.summary << '\n';
    stream << "kind=" << packageKindName(manifest.kind) << '\n'
           << "category=" << packageCategoryName(manifest.category) << '\n'
           << "payload=" << packagePayloadName(manifest.payload) << '\n'
           << "audience=" << packageAudienceName(manifest.audience) << '\n'
           << "channel=" << updateChannelName(manifest.channel) << '\n'
           << "version=" << manifest.version << '\n'
           << "provider_abi=" << manifest.providerABIVersion << '\n'
           << "minimum_mosaic_abi=" << manifest.minimumMosaicABI << '\n'
           << "bootstrap=" << (manifest.bootstrapRequired ? "true" : "false") << '\n'
           << "auto_update=" << (manifest.autoUpdate ? "true" : "false") << '\n'
           << "depends=";
    for (size_t index = 0; index < manifest.dependencies.size(); ++index) {
        if (index) stream << ',';
        stream << manifest.dependencies[index];
    }
    stream << "\ncommands=";
    for (size_t index = 0; index < manifest.commands.size(); ++index) {
        if (index) stream << ',';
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

std::optional<RuntimePackageArtifact> selectRuntimeArtifact(const RuntimePackageManifest& manifest,
                                                            std::string_view platform,
                                                            std::string_view architecture) {
    for (const auto& artifact : manifest.artifacts) {
        if (artifact.platform == platform && artifact.architecture == architecture) return artifact;
    }
    return std::nullopt;
}

core::Status validateRuntimePackageManifest(const RuntimePackageManifest& manifest, uint32_t mosaicABI) {
    if (manifest.schemaVersion != 1 || manifest.providerABIVersion != 1)
        return core::Status::error(core::StatusCode::Unsupported, "unsupported package/provider ABI");
    if (manifest.minimumMosaicABI > mosaicABI)
        return core::Status::error(core::StatusCode::Unsupported, "package requires newer Mosaic ABI");
    if (!safeToken(manifest.packageID) || manifest.version.empty())
        return core::Status::error(core::StatusCode::InvalidFormat, "package identity is incomplete");
    if (manifest.payload == RuntimePackagePayload::NativeProvider && manifest.commands.empty())
        return core::Status::error(core::StatusCode::InvalidFormat, "provider package has no commands");
    if (manifest.payload == RuntimePackagePayload::CompatibilityPack && manifest.bootstrapRequired)
        return core::Status::error(core::StatusCode::InvalidFormat, "compatibility pack cannot be a bootstrap provider");
    if (!safeDisplayText(manifest.displayName, 128) || !safeDisplayText(manifest.summary, 512))
        return core::Status::error(core::StatusCode::InvalidFormat, "invalid package display metadata");

    std::unordered_set<std::string> uniqueDependencies;
    for (const auto& dependency : manifest.dependencies) {
        if (!safeToken(dependency) || dependency == manifest.packageID || !uniqueDependencies.insert(dependency).second)
            return core::Status::error(core::StatusCode::InvalidFormat, "invalid package dependency");
    }
    for (const auto& command : manifest.commands) {
        if (!safeToken(command)) return core::Status::error(core::StatusCode::InvalidFormat, "invalid package command name");
    }
    if (manifest.artifacts.empty()) return core::Status::error(core::StatusCode::InvalidFormat, "package has no artifacts");
    for (const auto& artifact : manifest.artifacts) {
        const bool commonValid = safeToken(artifact.platform) && safeToken(artifact.architecture) &&
            artifact.url.rfind("https://", 0) == 0 && isHex64(artifact.sha256) &&
            !artifact.entryLibrary.empty() && artifact.entryLibrary.front() != '/' &&
            artifact.entryLibrary.find("..") == std::string::npos && artifact.size > 0;
        if (!commonValid)
            return core::Status::error(core::StatusCode::InvalidFormat, "invalid package artifact");
        if (manifest.payload == RuntimePackagePayload::NativeProvider && !safeToken(artifact.providerSymbol))
            return core::Status::error(core::StatusCode::InvalidFormat, "invalid provider symbol");
        if (manifest.payload == RuntimePackagePayload::CompatibilityPack && !supportPackEntry(artifact.entryLibrary))
            return core::Status::error(core::StatusCode::InvalidFormat, "compatibility payload entry must end in .mosaicpack");
    }
    return core::Status::ok();
}

}  // namespace mosaic::runtime
