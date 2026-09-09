/*
 * Mosaic — persistent userland environment profile implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Desktop-like sandbox layout and durable user-exported variables.
 * Changelog:
 * - 2026-08-29: provision sandboxed /tmp and TMPDIR for installers.
 * - 2026-08-29: restrict profile permissions and complete build dependencies.
 * - 2026-08-29: initial implementation.
 */
#include <mosaic/runtime/UserlandEnvironment.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <random>
#include <system_error>
#include <vector>

namespace mosaic::runtime {
namespace {

using mosaic::core::Status;
using mosaic::core::StatusCode;

bool validUser(std::string_view value) {
    if (value.empty() || value.size() > 64) return false;
    return std::all_of(value.begin(), value.end(), [](unsigned char c) {
        return std::isalnum(c) || c == '_' || c == '-';
    });
}

bool validKey(std::string_view value) {
    if (value.empty() || !(std::isalpha(static_cast<unsigned char>(value.front())) || value.front() == '_')) return false;
    return std::all_of(value.begin() + 1, value.end(), [](unsigned char c) {
        return std::isalnum(c) || c == '_';
    });
}

bool safeValue(std::string_view value) {
    return value.find('\0') == std::string_view::npos &&
           value.find('\n') == std::string_view::npos &&
           value.find('\r') == std::string_view::npos;
}

bool persistentKey(std::string_view key) {
    if (key == "PWD" || key == "OLDPWD" || key == "SHLVL" || key == "_") return false;
    return !key.starts_with("MOSAIC_RUNNER_") &&
           !key.starts_with("MOSAIC_GUEST_") &&
           !key.starts_with("MOSAIC_RUNTIME_INTERNAL_");
}

std::string guestHome(std::string_view user) {
    return "/home/" + std::string(user);
}

std::string randomSuffix() {
    std::random_device source;
    return std::to_string((static_cast<unsigned long long>(source()) << 32) ^ source());
}

}  // namespace

UserlandEnvironmentProfile::UserlandEnvironmentProfile(std::filesystem::path root,
                                                       std::string userName)
    : root_(std::move(root)), userName_(std::move(userName)) {
    if (!validUser(userName_)) userName_ = "admin";
    paths_.home = root_ / "home" / userName_;
    paths_.localBin = paths_.home / ".local" / "bin";
    paths_.configHome = paths_.home / ".config";
    paths_.cacheHome = paths_.home / ".cache";
    paths_.dataHome = paths_.home / ".local" / "share";
    paths_.stateHome = paths_.home / ".local" / "state";
    paths_.npmPrefix = paths_.home / ".local" / "npm";
    paths_.pythonUserBase = paths_.home / ".local" / "python";
    paths_.profileFile = paths_.configHome / "mosaic" / "environment";
}

Status UserlandEnvironmentProfile::prepare() {
    std::error_code ec;
    const std::filesystem::path tmp = root_ / "tmp";
    for (const auto& directory : {
             paths_.home, paths_.localBin, paths_.configHome, paths_.cacheHome,
             paths_.dataHome, paths_.stateHome, paths_.npmPrefix / "bin",
             paths_.pythonUserBase / "bin", paths_.profileFile.parent_path(), tmp}) {
        std::filesystem::create_directories(directory, ec);
        if (ec) return Status::error(StatusCode::InternalError, "cannot create userland environment directory");
    }
    std::filesystem::permissions(tmp,
        std::filesystem::perms::owner_all,
        std::filesystem::perm_options::replace, ec);
    if (ec) return Status::error(StatusCode::InternalError, "cannot restrict userland temporary directory");
    return Status::ok();
}

process::CommandEnvironment UserlandEnvironmentProfile::makeEnvironment() const {
    process::CommandEnvironment environment;
    environment.root = root_;
    environment.cwd = paths_.home;
    const std::string home = guestHome(userName_);
    environment.variables = {
        {"HOME", home}, {"USER", userName_}, {"LOGNAME", userName_},
        {"SHELL", "/bin/sh"}, {"PWD", home}, {"TMPDIR", "/tmp"},
        {"TERM", "xterm-256color"}, {"COLORTERM", "truecolor"},
        {"LANG", "en_US.UTF-8"}, {"LC_ALL", "en_US.UTF-8"},
        {"XDG_CONFIG_HOME", home + "/.config"}, {"XDG_CACHE_HOME", home + "/.cache"},
        {"XDG_DATA_HOME", home + "/.local/share"}, {"XDG_STATE_HOME", home + "/.local/state"},
        {"NPM_CONFIG_PREFIX", home + "/.local/npm"}, {"npm_config_prefix", home + "/.local/npm"},
        {"PYTHONUSERBASE", home + "/.local/python"}, {"PIP_USER", "1"},
        {"PATH", home + "/.local/bin:" + home + "/.local/npm/bin:" +
                 home + "/.local/python/bin:/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin"},
    };
    return environment;
}

Status UserlandEnvironmentProfile::load(process::CommandEnvironment& environment) const {
    environment = makeEnvironment();
    std::ifstream stream(paths_.profileFile, std::ios::binary);
    if (!stream) return Status::ok();
    std::string line;
    size_t lines = 0;
    while (std::getline(stream, line)) {
        if (++lines > 4096 || line.size() > 64 * 1024) {
            return Status::error(StatusCode::InvalidFormat, "persistent environment exceeds limits");
        }
        if (line.empty() || line.front() == '#') continue;
        const size_t separator = line.find('=');
        if (separator == std::string::npos) continue;
        const std::string key = line.substr(0, separator);
        const std::string value = line.substr(separator + 1);
        if (!validKey(key) || !safeValue(value) || !persistentKey(key)) continue;
        environment.variables[key] = value;
    }
    environment.root = root_;
    environment.cwd = paths_.home;
    environment.variables["PWD"] = guestHome(userName_);
    return Status::ok();
}

Status UserlandEnvironmentProfile::save(const process::CommandEnvironment& environment) const {
    std::error_code ec;
    std::filesystem::create_directories(paths_.profileFile.parent_path(), ec);
    if (ec) return Status::error(StatusCode::InternalError, "cannot create environment profile directory");

    std::vector<std::pair<std::string, std::string>> values;
    values.reserve(environment.variables.size());
    for (const auto& [key, value] : environment.variables) {
        if (validKey(key) && safeValue(value) && persistentKey(key)) values.emplace_back(key, value);
    }
    std::sort(values.begin(), values.end());
    const auto temporary = paths_.profileFile.string() + ".tmp-" + randomSuffix();
    {
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        if (!stream) return Status::error(StatusCode::InternalError, "cannot write persistent environment");
        stream << "# Mosaic persistent userland environment v1\n";
        for (const auto& [key, value] : values) stream << key << '=' << value << '\n';
        stream.flush();
        if (!stream) {
            std::filesystem::remove(temporary, ec);
            return Status::error(StatusCode::InternalError, "cannot flush persistent environment");
        }
    }
#if !defined(_WIN32)
    std::filesystem::permissions(temporary,
        std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
        std::filesystem::perm_options::replace, ec);
    if (ec) {
        std::filesystem::remove(temporary, ec);
        return Status::error(StatusCode::InternalError, "cannot restrict environment profile permissions");
    }
#endif
    std::filesystem::rename(temporary, paths_.profileFile, ec);
    if (ec) {
        std::filesystem::remove(paths_.profileFile, ec);
        ec.clear();
        std::filesystem::rename(temporary, paths_.profileFile, ec);
    }
    if (ec) {
        std::filesystem::remove(temporary, ec);
        return Status::error(StatusCode::InternalError, "cannot atomically persist environment");
    }
    return Status::ok();
}

}  // namespace mosaic::runtime
