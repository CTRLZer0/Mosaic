/*
 * Mosaic — virtual command builtins.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: sandboxed filesystem-mutating commands used by the virtual CLI runtime.
 * Changelog:
 * - 2026-08-29 — support mv -T/-h/-f atomic symlink replacement forms.
 * - 2026-08-29 — add chmod, ln, mktemp and install for POSIX installers.
 * - 2026-08-27 — initial mkdir/rmdir/touch/cp/mv/rm compatibility set.
 */
#include <mosaic/process/CommandRuntime.h>
#include "CommandRuntimeInternal.h"

#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <sys/stat.h>

namespace mosaic::process::detail {
namespace {

bool samePath(const std::filesystem::path& left, const std::filesystem::path& right) {
    return left.lexically_normal() == right.lexically_normal();
}

bool pathContains(const std::filesystem::path& parent, const std::filesystem::path& child) {
    const auto normalizedParent = parent.lexically_normal();
    const auto normalizedChild = child.lexically_normal();
    auto left = normalizedParent.begin();
    auto right = normalizedChild.begin();
    for (; left != normalizedParent.end(); ++left, ++right) {
        if (right == normalizedChild.end() || *left != *right) return false;
    }
    return true;
}

CommandResult mutateFailure(const std::string& name, const std::string& subject,
                            const std::error_code& error) {
    return failure(1, name + ": " + subject + ": " + error.message());
}

std::optional<std::filesystem::perms> parseMode(std::string_view text) {
    if (text.size() < 3 || text.size() > 4) return std::nullopt;
    unsigned value = 0;
    for (const char c : text) {
        if (c < '0' || c > '7') return std::nullopt;
        value = (value << 3) | static_cast<unsigned>(c - '0');
    }
    using perms = std::filesystem::perms;
    perms result = perms::none;
    if (value & 0400) result |= perms::owner_read;
    if (value & 0200) result |= perms::owner_write;
    if (value & 0100) result |= perms::owner_exec;
    if (value & 0040) result |= perms::group_read;
    if (value & 0020) result |= perms::group_write;
    if (value & 0010) result |= perms::group_exec;
    if (value & 0004) result |= perms::others_read;
    if (value & 0002) result |= perms::others_write;
    if (value & 0001) result |= perms::others_exec;
    return result;
}

std::optional<std::filesystem::perms> applySymbolicMode(
    std::string_view text, std::filesystem::perms current, bool isDirectory) {
    using perms = std::filesystem::perms;
    if (text.empty()) return std::nullopt;
    size_t cursor = 0;
    while (cursor < text.size()) {
        bool owner = false, group = false, others = false;
        bool explicitWho = false;
        while (cursor < text.size()) {
            const char c = text[cursor];
            if (c == 'u') { owner = true; explicitWho = true; }
            else if (c == 'g') { group = true; explicitWho = true; }
            else if (c == 'o') { others = true; explicitWho = true; }
            else if (c == 'a') { owner = group = others = true; explicitWho = true; }
            else break;
            ++cursor;
        }
        if (!explicitWho) owner = group = others = true;
        if (cursor >= text.size() || (text[cursor] != '+' && text[cursor] != '-' && text[cursor] != '='))
            return std::nullopt;
        const char op = text[cursor++];
        perms bits = perms::none;
        bool sawPermission = false;
        while (cursor < text.size() && text[cursor] != ',') {
            const char c = text[cursor++];
            sawPermission = true;
            const bool anyExec = (current & (perms::owner_exec | perms::group_exec | perms::others_exec)) != perms::none;
            if (c == 'r') {
                if (owner) bits |= perms::owner_read;
                if (group) bits |= perms::group_read;
                if (others) bits |= perms::others_read;
            } else if (c == 'w') {
                if (owner) bits |= perms::owner_write;
                if (group) bits |= perms::group_write;
                if (others) bits |= perms::others_write;
            } else if (c == 'x' || (c == 'X' && (isDirectory || anyExec))) {
                if (owner) bits |= perms::owner_exec;
                if (group) bits |= perms::group_exec;
                if (others) bits |= perms::others_exec;
            } else if (c == 'X') {
                // Conditional execute with a false condition adds no bits.
            } else if (c == 's') {
                if (owner) bits |= perms::set_uid;
                if (group) bits |= perms::set_gid;
            } else if (c == 't') {
                bits |= perms::sticky_bit;
            } else {
                return std::nullopt;
            }
        }
        if (!sawPermission && op != '=') return std::nullopt;
        perms selected = perms::none;
        if (owner) selected |= perms::owner_read | perms::owner_write | perms::owner_exec | perms::set_uid;
        if (group) selected |= perms::group_read | perms::group_write | perms::group_exec | perms::set_gid;
        if (others) selected |= perms::others_read | perms::others_write | perms::others_exec | perms::sticky_bit;
        if (op == '+') current |= bits;
        else if (op == '-') current &= ~bits;
        else current = (current & ~selected) | bits;
        if (cursor < text.size()) ++cursor;  // comma
    }
    return current;
}

std::string randomToken() {
    static constexpr char alphabet[] = "abcdefghijklmnopqrstuvwxyz0123456789";
    std::random_device source;
    std::string token(10, 'x');
    for (char& c : token) c = alphabet[source() % (sizeof(alphabet) - 1)];
    return token;
}

}  // namespace

std::optional<CommandResult> runWriteBuiltin(const CommandRuntime& runtime,
                                             const std::vector<std::string>& argv,
                                             CommandEnvironment& environment,
                                             std::string_view standardInput,
                                             const std::string& name) {
    (void)runtime;
    (void)standardInput;

    if (name == "chmod") {
        if (argv.size() < 3) return failure(kUsageError, "chmod: expected mode and operand");
        const auto numericMode = parseMode(argv[1]);
        CommandResult result;
        for (size_t index = 2; index < argv.size(); ++index) {
            std::string error;
            const auto path = resolvePath(environment, argv[index], false, error);
            if (!path.has_value()) {
                result.exitCode = 1;
                result.stderrText += "chmod: " + error + "\n";
                continue;
            }
            std::error_code ec;
            auto mode = numericMode;
            if (!mode.has_value()) {
                const auto status = std::filesystem::status(*path, ec);
                if (!ec) mode = applySymbolicMode(argv[1], status.permissions(),
                                                   std::filesystem::is_directory(status));
                if (ec || !mode.has_value()) {
                    result.exitCode = 1;
                    result.stderrText += "chmod: invalid mode: " + argv[1] + "\n";
                    continue;
                }
            }
            std::filesystem::permissions(*path, *mode, std::filesystem::perm_options::replace, ec);
            if (ec) {
                result.exitCode = 1;
                result.stderrText += "chmod: " + argv[index] + ": " + ec.message() + "\n";
            }
        }
        return result;
    }

    if (name == "ln") {
        bool symbolic = false;
        bool force = false;
        std::vector<std::string> operands;
        for (size_t index = 1; index < argv.size(); ++index) {
            if (argv[index] == "-s") symbolic = true;
            else if (argv[index] == "-f") force = true;
            else if (argv[index] == "-sf" || argv[index] == "-fs") { symbolic = true; force = true; }
            else if (!argv[index].empty() && argv[index][0] == '-') return failure(kUsageError, "ln: unsupported option");
            else operands.push_back(argv[index]);
        }
        if (operands.size() != 2) return failure(kUsageError, "ln: expected target and link name");
        std::string error;
        const auto linkPath = resolveMutationLeaf(environment, operands[1], error);
        if (!linkPath.has_value()) return failure(1, "ln: " + error);
        std::error_code ec;
        if (force) std::filesystem::remove(*linkPath, ec);
        ec.clear();
        if (symbolic) {
            // Native absolute symlink targets are interpreted against the iOS
            // filesystem root, not Mosaic's guest root. Resolve the POSIX guest
            // target first, then store a relative host-side target so kernel
            // symlink traversal remains confined to the movable VFS tree.
            const std::filesystem::path requestedTarget(operands[0]);
            std::filesystem::path guestLink = std::filesystem::path(operands[1]);
            if (!guestLink.is_absolute()) {
                guestLink = std::filesystem::path(guestPathFor(environment, environment.cwd)) / guestLink;
            }
            guestLink = guestLink.lexically_normal();
            std::filesystem::path guestTarget = requestedTarget.is_absolute()
                ? requestedTarget
                : (guestLink.parent_path() / requestedTarget).lexically_normal();
            const auto target = resolvePath(environment, guestTarget.generic_string(), true, error);
            if (!target.has_value()) return failure(1, "ln: " + error);
            const auto nativeRelativeTarget = target->lexically_relative(linkPath->parent_path());
            if (nativeRelativeTarget.empty()) return failure(1, "ln: cannot represent target inside VFS");
            std::filesystem::create_symlink(nativeRelativeTarget, *linkPath, ec);
        } else {
            const auto target = resolvePath(environment, operands[0], false, error);
            if (!target.has_value()) return failure(1, "ln: " + error);
            std::filesystem::create_hard_link(*target, *linkPath, ec);
        }
        if (ec) return mutateFailure("ln", operands[1], ec);
        return CommandResult{};
    }

    if (name == "mktemp") {
        bool directory = false;
        std::string templ = "/tmp/tmp.XXXXXXXXXX";
        for (size_t index = 1; index < argv.size(); ++index) {
            if (argv[index] == "-d") directory = true;
            else if (!argv[index].empty() && argv[index][0] == '-') return failure(kUsageError, "mktemp: unsupported option");
            else templ = argv[index];
        }
        const size_t marker = templ.find("XXXXXX");
        if (marker == std::string::npos) return failure(kUsageError, "mktemp: template must contain XXXXXX");
        CommandResult result;
        for (int attempt = 0; attempt < 64; ++attempt) {
            std::string candidate = templ;
            candidate.replace(marker, 6, randomToken().substr(0, 6));
            std::string error;
            const auto path = resolvePath(environment, candidate, true, error);
            if (!path.has_value()) return failure(1, "mktemp: " + error);
            std::error_code ec;
            bool created = false;
            if (directory) created = std::filesystem::create_directory(*path, ec);
            else {
                std::ofstream file(*path, std::ios::binary | std::ios::out | std::ios::trunc);
                created = static_cast<bool>(file);
            }
            if (!ec && created) {
                result.stdoutText = guestPathFor(environment, *path) + "\n";
                return result;
            }
        }
        return failure(1, "mktemp: cannot create temporary path");
    }

    if (name == "install") {
        std::optional<std::filesystem::perms> mode;
        bool createDirs = false;
        std::vector<std::string> operands;
        for (size_t index = 1; index < argv.size(); ++index) {
            if (argv[index] == "-d") createDirs = true;
            else if (argv[index] == "-m" && index + 1 < argv.size()) {
                mode = parseMode(argv[++index]);
                if (!mode.has_value()) return failure(kUsageError, "install: invalid mode");
            } else if (!argv[index].empty() && argv[index][0] == '-') {
                return failure(kUsageError, "install: unsupported option");
            } else operands.push_back(argv[index]);
        }
        if (createDirs) {
            CommandResult result;
            for (const auto& operand : operands) {
                std::string error;
                const auto path = resolvePath(environment, operand, true, error);
                if (!path.has_value()) return failure(1, "install: " + error);
                std::error_code ec;
                std::filesystem::create_directories(*path, ec);
                if (ec) return mutateFailure("install", operand, ec);
                if (mode.has_value()) std::filesystem::permissions(*path, *mode, std::filesystem::perm_options::replace, ec);
                if (ec) return mutateFailure("install", operand, ec);
            }
            return result;
        }
        if (operands.size() != 2) return failure(kUsageError, "install: expected source and destination");
        std::string error;
        const auto source = resolvePath(environment, operands[0], false, error);
        auto destination = resolvePath(environment, operands[1], true, error);
        if (!source.has_value() || !destination.has_value()) return failure(1, "install: " + error);
        std::error_code ec;
        if (std::filesystem::is_directory(*destination, ec)) *destination /= source->filename();
        ec.clear();
        std::filesystem::copy_file(*source, *destination, std::filesystem::copy_options::overwrite_existing, ec);
        if (ec) return mutateFailure("install", operands[0], ec);
        if (mode.has_value()) std::filesystem::permissions(*destination, *mode, std::filesystem::perm_options::replace, ec);
        if (ec) return mutateFailure("install", operands[1], ec);
        return CommandResult{};
    }

    if (name == "mkdir") {
        bool parents = false;
        std::vector<std::string> operands;
        for (size_t index = 1; index < argv.size(); ++index) {
            if (argv[index] == "-p") parents = true;
            else if (!argv[index].empty() && argv[index][0] == '-') return failure(kUsageError, "mkdir: unsupported option");
            else operands.push_back(argv[index]);
        }
        if (operands.empty()) return failure(kUsageError, "mkdir: missing operand");
        CommandResult result;
        for (const auto& operand : operands) {
            std::string error;
            const auto path = resolvePath(environment, operand, true, error);
            if (!path.has_value()) { result.exitCode = 1; result.stderrText += "mkdir: " + error + "\n"; continue; }
            std::error_code ec;
            if (parents) std::filesystem::create_directories(*path, ec);
            else std::filesystem::create_directory(*path, ec);
            if (ec) { result.exitCode = 1; result.stderrText += "mkdir: " + operand + ": " + ec.message() + "\n"; }
        }
        return result;
    }

    if (name == "mkfifo") {
        if (argv.size() < 2) return failure(kUsageError, "mkfifo: missing operand");
        CommandResult result;
        for (size_t index = 1; index < argv.size(); ++index) {
            if (!argv[index].empty() && argv[index][0] == '-') {
                return failure(kUsageError, "mkfifo: unsupported option");
            }
            std::string error;
            const auto path = resolvePath(environment, argv[index], true, error);
            if (!path.has_value()) {
                result.exitCode = 1;
                result.stderrText += "mkfifo: " + error + "\n";
                continue;
            }
#if defined(_WIN32)
            // A Win32 named pipe has no durable filesystem node equivalent to
            // POSIX mkfifo(2). Do not fake one: callers can detect the missing
            // capability instead of receiving a regular file with wrong semantics.
            result.exitCode = 1;
            result.stderrText += "mkfifo: " + argv[index] +
                ": named FIFO nodes are unavailable on this Windows host\n";
#else
            errno = 0;
            if (::mkfifo(path->c_str(), 0666) != 0) {
                result.exitCode = 1;
                result.stderrText += "mkfifo: " + argv[index] + ": " +
                    std::string(std::strerror(errno)) + "\n";
            }
#endif
        }
        return result;
    }

    if (name == "rmdir") {
        if (argv.size() < 2) return failure(kUsageError, "rmdir: missing operand");
        std::string normalizationError;
        const auto normalized = normalizedEnvironment(environment, normalizationError);
        if (!normalized.has_value()) return failure(kIoError, "rmdir: " + normalizationError);
        CommandResult result;
        for (size_t index = 1; index < argv.size(); ++index) {
            if (!argv[index].empty() && argv[index][0] == '-') return failure(kUsageError, "rmdir: unsupported option");
            std::string error;
            const auto path = resolvePath(environment, argv[index], false, error);
            if (!path.has_value()) { result.exitCode = 1; result.stderrText += "rmdir: " + error + "\n"; continue; }
            if (samePath(*path, normalized->root)) { result.exitCode = 1; result.stderrText += "rmdir: refusing to remove Mosaic command root\n"; continue; }
            std::error_code ec;
            const bool removed = std::filesystem::remove(*path, ec);
            if (ec || !removed) { result.exitCode = 1; result.stderrText += "rmdir: " + argv[index] + ": " + (ec ? ec.message() : "directory not empty") + "\n"; }
        }
        return result;
    }

    if (name == "touch") {
        if (argv.size() < 2) return failure(kUsageError, "touch: missing file operand");
        CommandResult result;
        for (size_t index = 1; index < argv.size(); ++index) {
            if (!argv[index].empty() && argv[index][0] == '-') return failure(kUsageError, "touch: unsupported option");
            std::string error;
            const auto path = resolvePath(environment, argv[index], true, error);
            if (!path.has_value()) { result.exitCode = 1; result.stderrText += "touch: " + error + "\n"; continue; }
            std::error_code ec;
            if (!std::filesystem::exists(*path, ec)) {
                std::ofstream create(*path, std::ios::binary | std::ios::app);
                if (!create) { result.exitCode = 1; result.stderrText += "touch: cannot create " + argv[index] + "\n"; continue; }
            }
            ec.clear();
            std::filesystem::last_write_time(*path, std::filesystem::file_time_type::clock::now(), ec);
            if (ec) { result.exitCode = 1; result.stderrText += "touch: " + argv[index] + ": " + ec.message() + "\n"; }
        }
        return result;
    }

    if (name == "rm") {
        bool recursive = false;
        bool force = false;
        std::vector<std::string> operands;
        for (size_t index = 1; index < argv.size(); ++index) {
            if (argv[index].size() > 1 && argv[index][0] == '-') {
                for (size_t flag = 1; flag < argv[index].size(); ++flag) {
                    if (argv[index][flag] == 'r' || argv[index][flag] == 'R') recursive = true;
                    else if (argv[index][flag] == 'f') force = true;
                    else return failure(kUsageError, "rm: unsupported option");
                }
            } else operands.push_back(argv[index]);
        }
        if (operands.empty()) return force ? CommandResult{} : failure(kUsageError, "rm: missing operand");
        std::string normalizationError;
        const auto normalized = normalizedEnvironment(environment, normalizationError);
        if (!normalized.has_value()) return failure(kIoError, "rm: " + normalizationError);

        CommandResult result;
        for (const auto& operand : operands) {
            std::string error;
            const auto path = resolvePath(environment, operand, force, error);
            if (!path.has_value()) { if (!force) { result.exitCode = 1; result.stderrText += "rm: " + error + "\n"; } continue; }
            if (samePath(*path, normalized->root)) { result.exitCode = 1; result.stderrText += "rm: refusing to remove Mosaic command root\n"; continue; }
            std::error_code ec;
            if (recursive) std::filesystem::remove_all(*path, ec);
            else {
                const bool removed = std::filesystem::remove(*path, ec);
                if (!removed && !force && !ec) ec = std::make_error_code(std::errc::operation_not_permitted);
            }
            if (ec && !force) { result.exitCode = 1; result.stderrText += "rm: " + operand + ": " + ec.message() + "\n"; }
        }
        return result;
    }

    if (name == "cp") {
        bool recursive = false;
        std::vector<std::string> operands;
        for (size_t index = 1; index < argv.size(); ++index) {
            if (argv[index].size() > 1 && argv[index][0] == '-') {
                for (size_t flag = 1; flag < argv[index].size(); ++flag) {
                    if (argv[index][flag] == 'r' || argv[index][flag] == 'R') recursive = true;
                    else if (argv[index][flag] == 'f') {}
                    else return failure(kUsageError, "cp: unsupported option");
                }
            } else operands.push_back(argv[index]);
        }
        if (operands.size() != 2) return failure(kUsageError, "cp: expected one source and one destination");
        std::string error;
        const auto source = resolvePath(environment, operands[0], false, error);
        if (!source.has_value()) return failure(1, "cp: " + error);
        auto destination = resolvePath(environment, operands[1], true, error);
        if (!destination.has_value()) return failure(1, "cp: " + error);
        std::error_code ec;
        const bool sourceIsDirectory = std::filesystem::is_directory(*source, ec);
        ec.clear();
        if (std::filesystem::is_directory(*destination, ec)) *destination /= source->filename();
        ec.clear();
        if (sourceIsDirectory && pathContains(*source, *destination)) return failure(1, "cp: refusing to copy a directory into itself");
        if (sourceIsDirectory) {
            if (!recursive) return failure(1, "cp: source is a directory; use -r");
            std::filesystem::copy(*source, *destination, std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing, ec);
        } else {
            std::filesystem::copy_file(*source, *destination, std::filesystem::copy_options::overwrite_existing, ec);
        }
        if (ec) return mutateFailure("cp", operands[0], ec);
        return CommandResult{};
    }

    if (name == "mv") {
        bool force = false;
        bool noTargetDirectory = false;
        std::vector<std::string> operands;
        for (size_t index = 1; index < argv.size(); ++index) {
            const std::string& argument = argv[index];
            if (argument == "--") {
                operands.insert(operands.end(), argv.begin() + static_cast<std::ptrdiff_t>(index + 1), argv.end());
                break;
            }
            if (argument.size() > 1 && argument[0] == '-') {
                for (size_t flag = 1; flag < argument.size(); ++flag) {
                    if (argument[flag] == 'f') force = true;
                    else if (argument[flag] == 'T' || argument[flag] == 'h') noTargetDirectory = true;
                    else return failure(kUsageError, "mv: unsupported option");
                }
                continue;
            }
            operands.push_back(argument);
        }
        if (operands.size() != 2) return failure(kUsageError, "mv: expected one source and one destination");

        std::string normalizationError;
        const auto normalized = normalizedEnvironment(environment, normalizationError);
        if (!normalized.has_value()) return failure(kIoError, "mv: " + normalizationError);
        std::string error;
        // Preserve the source leaf itself when it is a symlink. Canonicalizing
        // it here would move the link target instead of the link, which breaks
        // the atomic `ln -s pending && mv -Tf pending current` installer idiom.
        const auto source = resolveMutationLeaf(environment, operands[0], error);
        if (!source.has_value()) return failure(1, "mv: " + error);
        if (samePath(*source, normalized->root)) return failure(1, "mv: refusing to move Mosaic command root");

        auto destination = noTargetDirectory
            ? resolveMutationLeaf(environment, operands[1], error)
            : resolvePath(environment, operands[1], true, error);
        if (!destination.has_value()) return failure(1, "mv: " + error);
        if (samePath(*destination, normalized->root)) return failure(1, "mv: refusing to replace Mosaic command root");

        std::error_code ec;
        const auto sourceStatus = std::filesystem::symlink_status(*source, ec);
        if (ec) return mutateFailure("mv", operands[0], ec);
        const bool sourceIsDirectory = std::filesystem::is_directory(sourceStatus);
        ec.clear();
        if (!noTargetDirectory && std::filesystem::is_directory(*destination, ec)) {
            *destination /= source->filename();
        }
        ec.clear();
        if (sourceIsDirectory && pathContains(*source, *destination)) {
            return failure(1, "mv: refusing to move a directory into itself");
        }

        std::filesystem::rename(*source, *destination, ec);
        if (!ec) return CommandResult{};

        // Darwin rename normally replaces a file/symlink atomically. If the
        // filesystem refuses that form, -f permits one bounded unlink+retry;
        // never recursively delete an existing directory here.
        if (force) {
            std::error_code removeError;
            const auto status = std::filesystem::symlink_status(*destination, removeError);
            if (!removeError && std::filesystem::exists(status) && !std::filesystem::is_directory(status)) {
                std::filesystem::remove(*destination, removeError);
                if (!removeError) {
                    ec.clear();
                    std::filesystem::rename(*source, *destination, ec);
                    if (!ec) return CommandResult{};
                }
            }
        }

        // Cross-device fallback remains sandboxed and preserves the original
        // source until the copy has completed successfully.
        ec.clear();
        if (sourceIsDirectory) {
            std::filesystem::copy(*source, *destination,
                std::filesystem::copy_options::recursive |
                std::filesystem::copy_options::overwrite_existing, ec);
        } else {
            std::filesystem::copy_file(*source, *destination,
                std::filesystem::copy_options::overwrite_existing, ec);
        }
        if (ec) return mutateFailure("mv", operands[0], ec);
        ec.clear();
        std::filesystem::remove_all(*source, ec);
        if (ec) return mutateFailure("mv", operands[0], ec);
        return CommandResult{};
    }

    return std::nullopt;
}

}  // namespace mosaic::process::detail
