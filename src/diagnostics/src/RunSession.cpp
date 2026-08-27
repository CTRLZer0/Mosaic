/*
 * Mosaic — persistent launch sessions and diagnostic logs.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: append-only run journal shared by frontends and execution backends.
 * Changelog:
 * - 2026-08-27: make concurrent session writes safe.
 */
#include <mosaic/diagnostics/RunSession.h>

#include <chrono>
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <limits>
#include <atomic>
#include <sstream>
#include <unistd.h>

namespace mosaic::diagnostics {

namespace {

uint64_t nowMillis() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
}

bool safeID(std::string_view id) {
    return !id.empty() && id.size() <= 128 &&
           std::all_of(id.begin(), id.end(), [](unsigned char character) {
               return std::isalnum(character) || character == '-' || character == '_' ||
                      character == '.';
           });
}

std::string quoteFree(std::string value) {
    for (char& character : value) {
        if (character == '\n' || character == '\r' || character == '=') character = ' ';
    }
    return value;
}

}  // namespace

RunSessionStore::RunSessionStore(std::string directory) : directory_(std::move(directory)) {}

std::string RunSessionStore::metadataPath(std::string_view sessionID) const {
    return (std::filesystem::path(directory_) / (std::string(sessionID) + ".meta")).string();
}

std::string RunSessionStore::eventsPath(std::string_view sessionID) const {
    return (std::filesystem::path(directory_) / (std::string(sessionID) + ".events")).string();
}

core::Status RunSessionStore::begin(RunSession session, std::string& sessionID) {
    std::lock_guard lock(mutex_);
    std::error_code error;
    std::filesystem::create_directories(directory_, error);
    if (error) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "unable to create run-session directory: " + directory_);
    }
    if (session.startedAtUnixMillis == 0) session.startedAtUnixMillis = nowMillis();
    if (session.id.empty()) {
        static std::atomic<uint64_t> sequence = 0;
        session.id = "run-" + std::to_string(session.startedAtUnixMillis) + "-" +
            std::to_string(getpid()) + "-" + std::to_string(++sequence);
    }
    if (!safeID(session.id)) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "run-session id contains unsafe characters");
    }
    const auto metadata = metadataPath(session.id);
    if (std::filesystem::exists(metadata)) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "run-session id already exists: " + session.id);
    }
    std::ofstream meta(metadata, std::ios::out | std::ios::trunc);
    if (!meta) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "unable to create run-session metadata");
    }
    meta << "id=" << session.id << '\n'
         << "started_at_unix_ms=" << session.startedAtUnixMillis << '\n'
         << "application=" << quoteFree(session.applicationIdentifier) << '\n'
         << "executable_hash=" << quoteFree(session.executableHash) << '\n'
         << "mosaic_version=" << quoteFree(session.mosaicVersion) << '\n'
         << "host_platform=" << quoteFree(session.hostPlatform) << '\n'
         << "runtime_configuration=" << quoteFree(session.runtimeConfiguration) << '\n'
         << "provider=" << quoteFree(session.provider) << '\n'
         << "compatibility_profile=" << quoteFree(session.compatibilityProfile) << '\n'
         << "execution_plan=" << quoteFree(session.executionPlan) << '\n';
    meta.flush();
    if (!meta) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "unable to write run-session metadata");
    }
    std::ofstream events(eventsPath(session.id), std::ios::out | std::ios::app);
    if (!events) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "unable to create run-session event log");
    }
    events << "event=started\toutcome=Running\n";
    sessionID = session.id;
    return core::Status::ok();
}

core::Status RunSessionStore::append(std::string_view sessionID, std::string_view stream,
                                     std::string_view line) {
    std::lock_guard lock(mutex_);
    if (!safeID(sessionID) || !std::filesystem::is_regular_file(metadataPath(sessionID))) {
        return core::Status::error(core::StatusCode::NotFound, "run-session does not exist");
    }
    std::ofstream events(eventsPath(sessionID), std::ios::out | std::ios::app);
    if (!events) return core::Status::error(core::StatusCode::InternalError, "unable to append run-session log");
    events << "stream=" << quoteFree(std::string(stream)) << "\tline=";
    for (const char character : line) {
        if (character == '\n' || character == '\r') events << ' ';
        else events << character;
    }
    events << '\n';
    return events ? core::Status::ok()
                  : core::Status::error(core::StatusCode::InternalError, "unable to flush run-session log");
}

core::Status RunSessionStore::finish(std::string_view sessionID, RunOutcome outcome, int exitCode) {
    std::lock_guard lock(mutex_);
    if (!safeID(sessionID) || !std::filesystem::is_regular_file(metadataPath(sessionID))) {
        return core::Status::error(core::StatusCode::NotFound, "run-session does not exist");
    }
    std::ofstream events(eventsPath(sessionID), std::ios::out | std::ios::app);
    if (!events) return core::Status::error(core::StatusCode::InternalError, "unable to append run-session result");
    events << "event=finished\toutcome=" << runOutcomeName(outcome)
           << "\texit_code=" << exitCode << '\n';
    return events ? core::Status::ok() : core::Status::error(
        core::StatusCode::InternalError, "unable to flush run-session result");
}

std::vector<RunSession> RunSessionStore::list() const {
    std::lock_guard lock(mutex_);
    std::vector<RunSession> result;
    std::error_code error;
    if (!std::filesystem::is_directory(directory_, error)) return result;
    for (const auto& entry : std::filesystem::directory_iterator(directory_, error)) {
        if (error || entry.path().extension() != ".meta") continue;
        std::ifstream meta(entry.path());
        RunSession session;
        bool malformed = false;
        std::string line;
        while (std::getline(meta, line)) {
            const auto separator = line.find('=');
            if (separator == std::string::npos) continue;
            const auto key = line.substr(0, separator);
            const auto value = line.substr(separator + 1);
            if (key == "id") session.id = value;
            else if (key == "started_at_unix_ms") {
                try {
                    size_t parsed = 0;
                    const auto timestamp = std::stoull(value, &parsed);
                    if (parsed != value.size()) malformed = true;
                    else session.startedAtUnixMillis = timestamp;
                } catch (...) {
                    malformed = true;
                }
            }
            else if (key == "application") session.applicationIdentifier = value;
            else if (key == "executable_hash") session.executableHash = value;
            else if (key == "mosaic_version") session.mosaicVersion = value;
            else if (key == "host_platform") session.hostPlatform = value;
            else if (key == "runtime_configuration") session.runtimeConfiguration = value;
            else if (key == "provider") session.provider = value;
            else if (key == "compatibility_profile") session.compatibilityProfile = value;
            else if (key == "execution_plan") session.executionPlan = value;
        }
        if (!malformed && safeID(session.id)) result.push_back(std::move(session));
        error.clear();
    }
    std::sort(result.begin(), result.end(), [](const auto& lhs, const auto& rhs) {
        return lhs.startedAtUnixMillis > rhs.startedAtUnixMillis;
    });
    return result;
}

core::Status RunSessionStore::exportMarkdown(std::string_view sessionID, std::string& output) const {
    std::lock_guard lock(mutex_);
    if (!safeID(sessionID)) return core::Status::error(core::StatusCode::InvalidFormat, "unsafe run-session id");
    std::ifstream meta(metadataPath(sessionID));
    if (!meta) return core::Status::error(core::StatusCode::NotFound, "run-session does not exist");
    std::ifstream events(eventsPath(sessionID));
    std::ostringstream result;
    result << "# Mosaic Run Session\n\n";
    std::string line;
    while (std::getline(meta, line)) {
        const auto separator = line.find('=');
        if (separator == std::string::npos) continue;
        result << "- **" << line.substr(0, separator) << ":** `"
               << line.substr(separator + 1) << "`\n";
    }
    result << "\n## Events\n\n";
    if (events) while (std::getline(events, line)) result << "- " << line << "\n";
    output = result.str();
    return core::Status::ok();
}

const char* runOutcomeName(RunOutcome outcome) {
    switch (outcome) {
        case RunOutcome::Running: return "Running";
        case RunOutcome::Succeeded: return "Succeeded";
        case RunOutcome::Failed: return "Failed";
        case RunOutcome::Crashed: return "Crashed";
        case RunOutcome::Terminated: return "Terminated";
    }
    return "Unknown";
}

}  // namespace mosaic::diagnostics
