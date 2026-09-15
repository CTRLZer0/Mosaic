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
#include <mosaic/platform/Process.h>

#include <chrono>
#include <array>
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <limits>
#include <atomic>
#include <sstream>
#if !defined(_WIN32)
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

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

constexpr size_t kMaximumMetadataBytes = 64U * 1024U;
constexpr size_t kMaximumEventLineBytes = 1024U * 1024U;
constexpr uint64_t kMaximumEventFileBytes = 64ULL * 1024ULL * 1024ULL;

bool boundedMetadata(const RunSession& session) {
    size_t total = session.id.size() + session.applicationIdentifier.size() +
        session.executableHash.size() + session.mosaicVersion.size() +
        session.hostPlatform.size() + session.runtimeConfiguration.size() +
        session.provider.size() + session.compatibilityProfile.size() +
        session.executionPlan.size();
    return total <= kMaximumMetadataBytes;
}

#if !defined(_WIN32)
class ScopedFD {
public:
    explicit ScopedFD(int fd = -1) noexcept : fd_(fd) {}
    ~ScopedFD() { if (fd_ >= 0) ::close(fd_); }
    ScopedFD(const ScopedFD&) = delete;
    ScopedFD& operator=(const ScopedFD&) = delete;
    int get() const noexcept { return fd_; }
private:
    int fd_;
};

int openDirectoryNoFollow(const std::string& directory) {
    int flags = O_RDONLY | O_DIRECTORY | O_CLOEXEC;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    return ::open(directory.c_str(), flags);
}

int openAtNoFollow(int directoryFD, const std::string& name, int flags, mode_t mode = 0) {
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    return mode == 0 ? ::openat(directoryFD, name.c_str(), flags)
                     : ::openat(directoryFD, name.c_str(), flags, mode);
}

bool regularFileFD(int fd) {
    struct stat attributes{};
    return fd >= 0 && ::fstat(fd, &attributes) == 0 && S_ISREG(attributes.st_mode);
}

bool writeAll(int fd, std::string_view bytes) {
    size_t written = 0;
    while (written < bytes.size()) {
        const auto result = ::write(fd, bytes.data() + written, bytes.size() - written);
        if (result < 0 && errno == EINTR) continue;
        if (result <= 0) return false;
        written += static_cast<size_t>(result);
    }
    return true;
}

bool readBounded(int fd, size_t maximum, std::string& out) {
    out.clear();
    std::array<char, 4096> buffer{};
    while (true) {
        const auto result = ::read(fd, buffer.data(), buffer.size());
        if (result < 0 && errno == EINTR) continue;
        if (result < 0) return false;
        if (result == 0) return true;
        const size_t count = static_cast<size_t>(result);
        if (out.size() > maximum || count > maximum - out.size()) return false;
        out.append(buffer.data(), count);
    }
}
#endif

std::string quoteFree(std::string value) {
    for (char& character : value) {
        if (character == '\n' || character == '\r' || character == '=') character = ' ';
    }
    return value;
}

bool parseMetadata(std::string_view text, RunSession& session) {
    std::istringstream meta{std::string(text)};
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
        } else if (key == "application") session.applicationIdentifier = value;
        else if (key == "executable_hash") session.executableHash = value;
        else if (key == "mosaic_version") session.mosaicVersion = value;
        else if (key == "host_platform") session.hostPlatform = value;
        else if (key == "runtime_configuration") session.runtimeConfiguration = value;
        else if (key == "provider") session.provider = value;
        else if (key == "compatibility_profile") session.compatibilityProfile = value;
        else if (key == "execution_plan") session.executionPlan = value;
    }
    return !malformed && safeID(session.id);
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
            std::to_string(mosaic::platform::currentProcessId()) + "-" + std::to_string(++sequence);
    }
    if (!safeID(session.id)) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "run-session id contains unsafe characters");
    }
    if (!boundedMetadata(session)) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "run-session metadata exceeds safety limit");
    }

    std::ostringstream metadataBody;
    metadataBody << "id=" << session.id << '\n'
                 << "started_at_unix_ms=" << session.startedAtUnixMillis << '\n'
                 << "application=" << quoteFree(session.applicationIdentifier) << '\n'
                 << "executable_hash=" << quoteFree(session.executableHash) << '\n'
                 << "mosaic_version=" << quoteFree(session.mosaicVersion) << '\n'
                 << "host_platform=" << quoteFree(session.hostPlatform) << '\n'
                 << "runtime_configuration=" << quoteFree(session.runtimeConfiguration) << '\n'
                 << "provider=" << quoteFree(session.provider) << '\n'
                 << "compatibility_profile=" << quoteFree(session.compatibilityProfile) << '\n'
                 << "execution_plan=" << quoteFree(session.executionPlan) << '\n';
    const std::string metadata = metadataBody.str();
    if (metadata.size() > kMaximumMetadataBytes) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "run-session metadata encoding exceeds safety limit");
    }

#if !defined(_WIN32)
    ScopedFD directoryFD(openDirectoryNoFollow(directory_));
    if (directoryFD.get() < 0) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "run-session directory must be a real directory");
    }
    const std::string metaName = session.id + ".meta";
    const std::string eventsName = session.id + ".events";
    ScopedFD meta(openAtNoFollow(directoryFD.get(), metaName,
                                 O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600));
    if (meta.get() < 0 || !regularFileFD(meta.get()) || !writeAll(meta.get(), metadata)) {
        if (meta.get() >= 0) (void)::unlinkat(directoryFD.get(), metaName.c_str(), 0);
        return core::Status::error(core::StatusCode::InternalError,
                                   "unable to create run-session metadata securely");
    }
    ScopedFD events(openAtNoFollow(directoryFD.get(), eventsName,
                                   O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600));
    if (events.get() < 0 || !regularFileFD(events.get()) ||
        !writeAll(events.get(), "event=started\toutcome=Running\n")) {
        (void)::unlinkat(directoryFD.get(), metaName.c_str(), 0);
        if (events.get() >= 0) (void)::unlinkat(directoryFD.get(), eventsName.c_str(), 0);
        return core::Status::error(core::StatusCode::InternalError,
                                   "unable to create run-session event log securely");
    }
#else
    const auto directoryState = std::filesystem::symlink_status(directory_, error);
    if (error || std::filesystem::is_symlink(directoryState) ||
        !std::filesystem::is_directory(directoryState)) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "run-session directory must be a real directory");
    }
    const auto metadataPathValue = metadataPath(session.id);
    const auto eventsPathValue = eventsPath(session.id);
    if (std::filesystem::exists(metadataPathValue, error) || std::filesystem::exists(eventsPathValue, error)) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "run-session id already exists: " + session.id);
    }
    std::ofstream meta(metadataPathValue, std::ios::out | std::ios::trunc);
    if (!meta || !(meta << metadata))
        return core::Status::error(core::StatusCode::InternalError, "unable to create run-session metadata");
    std::ofstream events(eventsPathValue, std::ios::out | std::ios::trunc);
    if (!events || !(events << "event=started\toutcome=Running\n"))
        return core::Status::error(core::StatusCode::InternalError, "unable to create run-session event log");
#endif
    sessionID = session.id;
    return core::Status::ok();
}

core::Status RunSessionStore::append(std::string_view sessionID, std::string_view stream,
                                     std::string_view line) {
    std::lock_guard lock(mutex_);
    if (!safeID(sessionID)) {
        return core::Status::error(core::StatusCode::InvalidFormat, "unsafe run-session id");
    }
    if (stream.size() > 256 || line.size() > kMaximumEventLineBytes) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "run-session event exceeds safety limit");
    }
    std::string sanitizedLine(line);
    for (char& character : sanitizedLine)
        if (character == '\n' || character == '\r') character = ' ';
    const std::string record = "stream=" + quoteFree(std::string(stream)) +
        "\tline=" + sanitizedLine + "\n";
    if (record.size() > kMaximumEventLineBytes) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "run-session event encoding exceeds safety limit");
    }
#if !defined(_WIN32)
    ScopedFD directoryFD(openDirectoryNoFollow(directory_));
    if (directoryFD.get() < 0)
        return core::Status::error(core::StatusCode::IntegrityFailure, "run-session directory is unsafe");
    ScopedFD meta(openAtNoFollow(directoryFD.get(), std::string(sessionID) + ".meta",
                                 O_RDONLY | O_CLOEXEC));
    if (meta.get() < 0 || !regularFileFD(meta.get()))
        return core::Status::error(core::StatusCode::NotFound, "run-session does not exist");
    ScopedFD events(openAtNoFollow(directoryFD.get(), std::string(sessionID) + ".events",
                                   O_WRONLY | O_APPEND | O_CLOEXEC));
    struct stat attributes{};
    if (events.get() < 0 || ::fstat(events.get(), &attributes) != 0 || !S_ISREG(attributes.st_mode))
        return core::Status::error(core::StatusCode::IntegrityFailure, "run-session event log is unsafe");
    const auto current = attributes.st_size < 0 ? kMaximumEventFileBytes + 1
                                                 : static_cast<uint64_t>(attributes.st_size);
    if (current > kMaximumEventFileBytes || record.size() > kMaximumEventFileBytes - current)
        return core::Status::error(core::StatusCode::ResourceExhausted, "run-session event log is full");
    return writeAll(events.get(), record)
        ? core::Status::ok()
        : core::Status::error(core::StatusCode::InternalError, "unable to append run-session log");
#else
    std::error_code error;
    const auto metaState = std::filesystem::symlink_status(metadataPath(sessionID), error);
    if (error || std::filesystem::is_symlink(metaState) || !std::filesystem::is_regular_file(metaState))
        return core::Status::error(core::StatusCode::NotFound, "run-session does not exist");
    const auto eventState = std::filesystem::symlink_status(eventsPath(sessionID), error);
    if (error || std::filesystem::is_symlink(eventState) || !std::filesystem::is_regular_file(eventState))
        return core::Status::error(core::StatusCode::IntegrityFailure, "run-session event log is unsafe");
    const auto size = std::filesystem::file_size(eventsPath(sessionID), error);
    if (error || size > kMaximumEventFileBytes || record.size() > kMaximumEventFileBytes - size)
        return core::Status::error(core::StatusCode::ResourceExhausted, "run-session event log is full");
    std::ofstream events(eventsPath(sessionID), std::ios::out | std::ios::app);
    return events && (events << record)
        ? core::Status::ok()
        : core::Status::error(core::StatusCode::InternalError, "unable to append run-session log");
#endif
}

core::Status RunSessionStore::finish(std::string_view sessionID, RunOutcome outcome, int exitCode) {
    std::lock_guard lock(mutex_);
    if (!safeID(sessionID))
        return core::Status::error(core::StatusCode::InvalidFormat, "unsafe run-session id");
    const std::string record = "event=finished\toutcome=" + std::string(runOutcomeName(outcome)) +
        "\texit_code=" + std::to_string(exitCode) + "\n";
#if !defined(_WIN32)
    ScopedFD directoryFD(openDirectoryNoFollow(directory_));
    if (directoryFD.get() < 0)
        return core::Status::error(core::StatusCode::IntegrityFailure, "run-session directory is unsafe");
    ScopedFD meta(openAtNoFollow(directoryFD.get(), std::string(sessionID) + ".meta",
                                 O_RDONLY | O_CLOEXEC));
    if (meta.get() < 0 || !regularFileFD(meta.get()))
        return core::Status::error(core::StatusCode::NotFound, "run-session does not exist");
    ScopedFD events(openAtNoFollow(directoryFD.get(), std::string(sessionID) + ".events",
                                   O_WRONLY | O_APPEND | O_CLOEXEC));
    struct stat attributes{};
    if (events.get() < 0 || ::fstat(events.get(), &attributes) != 0 || !S_ISREG(attributes.st_mode))
        return core::Status::error(core::StatusCode::IntegrityFailure, "run-session event log is unsafe");
    const auto current = attributes.st_size < 0 ? kMaximumEventFileBytes + 1
                                                 : static_cast<uint64_t>(attributes.st_size);
    if (current > kMaximumEventFileBytes || record.size() > kMaximumEventFileBytes - current)
        return core::Status::error(core::StatusCode::ResourceExhausted, "run-session event log is full");
    return writeAll(events.get(), record)
        ? core::Status::ok()
        : core::Status::error(core::StatusCode::InternalError, "unable to append run-session result");
#else
    std::error_code error;
    const auto metaState = std::filesystem::symlink_status(metadataPath(sessionID), error);
    if (error || std::filesystem::is_symlink(metaState) || !std::filesystem::is_regular_file(metaState))
        return core::Status::error(core::StatusCode::NotFound, "run-session does not exist");
    const auto eventState = std::filesystem::symlink_status(eventsPath(sessionID), error);
    if (error || std::filesystem::is_symlink(eventState) || !std::filesystem::is_regular_file(eventState))
        return core::Status::error(core::StatusCode::IntegrityFailure, "run-session event log is unsafe");
    std::ofstream events(eventsPath(sessionID), std::ios::out | std::ios::app);
    return events && (events << record)
        ? core::Status::ok()
        : core::Status::error(core::StatusCode::InternalError, "unable to append run-session result");
#endif
}

std::vector<RunSession> RunSessionStore::list() const {
    std::lock_guard lock(mutex_);
    std::vector<RunSession> result;
    std::error_code error;
#if !defined(_WIN32)
    ScopedFD directoryFD(openDirectoryNoFollow(directory_));
    if (directoryFD.get() < 0) return result;
#endif
    if (!std::filesystem::is_directory(directory_, error)) return result;
    for (const auto& entry : std::filesystem::directory_iterator(directory_, error)) {
        if (error || entry.path().extension() != ".meta") continue;
        const std::string expectedID = entry.path().stem().string();
        if (!safeID(expectedID)) continue;
        std::string text;
#if !defined(_WIN32)
        const std::string name = entry.path().filename().string();
        ScopedFD meta(openAtNoFollow(directoryFD.get(), name, O_RDONLY | O_CLOEXEC));
        struct stat attributes{};
        if (meta.get() < 0 || ::fstat(meta.get(), &attributes) != 0 ||
            !S_ISREG(attributes.st_mode) || attributes.st_size < 0 ||
            static_cast<uint64_t>(attributes.st_size) > kMaximumMetadataBytes ||
            !readBounded(meta.get(), kMaximumMetadataBytes, text)) {
            continue;
        }
#else
        const auto status = std::filesystem::symlink_status(entry.path(), error);
        if (error || std::filesystem::is_symlink(status) || !std::filesystem::is_regular_file(status)) {
            error.clear();
            continue;
        }
        const auto size = std::filesystem::file_size(entry.path(), error);
        if (error || size > kMaximumMetadataBytes) { error.clear(); continue; }
        std::ifstream meta(entry.path(), std::ios::binary);
        text.assign(std::istreambuf_iterator<char>(meta), std::istreambuf_iterator<char>());
#endif
        RunSession session;
        if (parseMetadata(text, session) && session.id == expectedID)
            result.push_back(std::move(session));
        error.clear();
    }
    std::sort(result.begin(), result.end(), [](const auto& lhs, const auto& rhs) {
        return lhs.startedAtUnixMillis > rhs.startedAtUnixMillis;
    });
    return result;
}

core::Status RunSessionStore::exportMarkdown(std::string_view sessionID, std::string& output) const {
    std::lock_guard lock(mutex_);
    if (!safeID(sessionID))
        return core::Status::error(core::StatusCode::InvalidFormat, "unsafe run-session id");
    std::string metadata;
    std::string eventsText;
#if !defined(_WIN32)
    ScopedFD directoryFD(openDirectoryNoFollow(directory_));
    if (directoryFD.get() < 0)
        return core::Status::error(core::StatusCode::IntegrityFailure, "run-session directory is unsafe");
    ScopedFD meta(openAtNoFollow(directoryFD.get(), std::string(sessionID) + ".meta",
                                 O_RDONLY | O_CLOEXEC));
    struct stat metaAttributes{};
    if (meta.get() < 0 || ::fstat(meta.get(), &metaAttributes) != 0 ||
        !S_ISREG(metaAttributes.st_mode) || metaAttributes.st_size < 0 ||
        static_cast<uint64_t>(metaAttributes.st_size) > kMaximumMetadataBytes ||
        !readBounded(meta.get(), kMaximumMetadataBytes, metadata)) {
        return core::Status::error(core::StatusCode::NotFound, "run-session does not exist");
    }
    ScopedFD events(openAtNoFollow(directoryFD.get(), std::string(sessionID) + ".events",
                                   O_RDONLY | O_CLOEXEC));
    struct stat eventAttributes{};
    if (events.get() < 0 || ::fstat(events.get(), &eventAttributes) != 0 ||
        !S_ISREG(eventAttributes.st_mode) || eventAttributes.st_size < 0 ||
        static_cast<uint64_t>(eventAttributes.st_size) > kMaximumEventFileBytes ||
        !readBounded(events.get(), static_cast<size_t>(kMaximumEventFileBytes), eventsText)) {
        return core::Status::error(core::StatusCode::IntegrityFailure, "run-session event log is unsafe");
    }
#else
    std::error_code error;
    const auto metaPath = metadataPath(sessionID);
    const auto eventPath = eventsPath(sessionID);
    const auto metaState = std::filesystem::symlink_status(metaPath, error);
    if (error || std::filesystem::is_symlink(metaState) || !std::filesystem::is_regular_file(metaState))
        return core::Status::error(core::StatusCode::NotFound, "run-session does not exist");
    const auto eventState = std::filesystem::symlink_status(eventPath, error);
    if (error || std::filesystem::is_symlink(eventState) || !std::filesystem::is_regular_file(eventState))
        return core::Status::error(core::StatusCode::IntegrityFailure, "run-session event log is unsafe");
    if (std::filesystem::file_size(metaPath, error) > kMaximumMetadataBytes || error)
        return core::Status::error(core::StatusCode::ResourceExhausted, "run-session metadata exceeds safety limit");
    if (std::filesystem::file_size(eventPath, error) > kMaximumEventFileBytes || error)
        return core::Status::error(core::StatusCode::ResourceExhausted, "run-session event log exceeds safety limit");
    std::ifstream meta(metaPath, std::ios::binary);
    std::ifstream events(eventPath, std::ios::binary);
    metadata.assign(std::istreambuf_iterator<char>(meta), std::istreambuf_iterator<char>());
    eventsText.assign(std::istreambuf_iterator<char>(events), std::istreambuf_iterator<char>());
#endif
    RunSession parsed;
    if (!parseMetadata(metadata, parsed) || parsed.id != sessionID)
        return core::Status::error(core::StatusCode::IntegrityFailure, "run-session metadata identity mismatch");

    std::ostringstream result;
    result << "# Mosaic Run Session\n\n";
    std::istringstream metaLines(metadata);
    std::string line;
    while (std::getline(metaLines, line)) {
        const auto separator = line.find('=');
        if (separator == std::string::npos) continue;
        result << "- **" << line.substr(0, separator) << ":** `"
               << line.substr(separator + 1) << "`\n";
    }
    result << "\n## Events\n\n";
    std::istringstream eventLines(eventsText);
    while (std::getline(eventLines, line)) result << "- " << line << "\n";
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
