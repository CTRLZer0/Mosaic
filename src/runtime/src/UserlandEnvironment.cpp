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
#include <mosaic/core/AtomicFile.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <system_error>
#include <vector>

#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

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
    auto consumeLine = [&](std::string line, size_t& lines) -> Status {
        if (++lines > 4096 || line.size() > 64 * 1024) {
            return Status::error(StatusCode::InvalidFormat, "persistent environment exceeds limits");
        }
        if (line.empty() || line.front() == '#') return Status::ok();
        const size_t separator = line.find('=');
        if (separator == std::string::npos) return Status::ok();
        const std::string key = line.substr(0, separator);
        const std::string value = line.substr(separator + 1);
        if (validKey(key) && safeValue(value) && persistentKey(key)) environment.variables[key] = value;
        return Status::ok();
    };

    size_t lines = 0;
#if !defined(_WIN32)
    int directory = ::open(root_.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (directory < 0) return Status::error(StatusCode::IntegrityFailure, "userland root is unavailable or unsafe");
    const auto relativeParent = paths_.profileFile.parent_path().lexically_relative(root_);
    if (relativeParent.empty() || relativeParent.is_absolute()) {
        ::close(directory);
        return Status::error(StatusCode::IntegrityFailure, "environment profile directory escapes userland root");
    }
    for (const auto& component : relativeParent) {
        if (component == ".") continue;
        if (component == ".." || component.empty()) {
            ::close(directory);
            return Status::error(StatusCode::IntegrityFailure, "environment profile directory escapes userland root");
        }
        const int next = ::openat(directory, component.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        const int openError = next < 0 ? errno : 0;
        ::close(directory);
        if (next < 0) return openError == ENOENT ? Status::ok()
            : Status::error(StatusCode::IntegrityFailure, "environment profile directory is unsafe");
        directory = next;
    }
    const int fd = ::openat(directory, paths_.profileFile.filename().c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    const int openError = fd < 0 ? errno : 0;
    ::close(directory);
    if (fd < 0) return openError == ENOENT ? Status::ok()
        : Status::error(StatusCode::IntegrityFailure, "environment profile is unsafe");
    struct stat attributes{};
    if (::fstat(fd, &attributes) != 0 || !S_ISREG(attributes.st_mode) || attributes.st_nlink != 1) {
        ::close(fd);
        return Status::error(StatusCode::IntegrityFailure, "environment profile is not a private regular file");
    }
    FILE* file = ::fdopen(fd, "r");
    if (file == nullptr) { ::close(fd); return Status::error(StatusCode::InternalError, "cannot read persistent environment"); }
    char* rawLine = nullptr;
    size_t capacity = 0;
    ssize_t length = 0;
    Status readStatus = Status::ok();
    while ((length = ::getline(&rawLine, &capacity, file)) >= 0) {
        size_t size = static_cast<size_t>(length);
        if (size != 0 && rawLine[size - 1] == '\n') --size;
        if (size != 0 && rawLine[size - 1] == '\r') --size;
        readStatus = consumeLine(std::string(rawLine, size), lines);
        if (!readStatus) break;
    }
    std::free(rawLine);
    if (::ferror(file) != 0 && readStatus) readStatus = Status::error(StatusCode::InternalError, "cannot read persistent environment");
    ::fclose(file);
    if (!readStatus) return readStatus;
#else
    std::error_code ec;
    const auto canonicalRoot = std::filesystem::weakly_canonical(root_, ec);
    const auto canonicalParent = std::filesystem::canonical(paths_.profileFile.parent_path(), ec);
    if (ec || !pathContained(canonicalRoot, canonicalParent)) return Status::ok();
    std::ifstream stream(paths_.profileFile, std::ios::binary);
    if (!stream) return Status::ok();
    std::string line;
    while (std::getline(stream, line)) {
        const auto status = consumeLine(std::move(line), lines);
        if (!status) return status;
    }
#endif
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
    const auto canonicalRoot = std::filesystem::weakly_canonical(root_, ec);
    if (ec) return Status::error(StatusCode::IntegrityFailure, "cannot validate userland root");
    const auto canonicalParent = std::filesystem::canonical(paths_.profileFile.parent_path(), ec);
    if (ec || !pathContained(canonicalRoot, canonicalParent)) {
        return Status::error(StatusCode::IntegrityFailure,
                             "environment profile directory escapes userland root");
    }

    mosaic::core::AtomicFilePublisher publisher;
    auto publishStatus = mosaic::core::AtomicFilePublisher::prepare(paths_.profileFile, publisher);
    if (!publishStatus) return publishStatus;
    {
        std::ofstream stream(publisher.temporaryPath(), std::ios::binary | std::ios::trunc);
        if (!stream) return Status::error(StatusCode::InternalError, "cannot write persistent environment");
        stream << "# Mosaic persistent userland environment v1\n";
        for (const auto& [key, value] : values) stream << key << '=' << value << '\n';
        stream.flush();
        if (!stream) return Status::error(StatusCode::InternalError, "cannot flush persistent environment");
    }
    publishStatus = publisher.commit();
    if (!publishStatus) return publishStatus;
    return Status::ok();
}

}  // namespace mosaic::runtime
