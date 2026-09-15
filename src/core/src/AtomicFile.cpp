/*
 * Mosaic — atomic file publication transaction.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <atomic>
#include <cerrno>
#include <chrono>
#include <filesystem>
#include <mosaic/core/AtomicFile.h>
#include <string>
#include <utility>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace mosaic::core {
namespace {

Status failure(StatusCode code, std::string_view message) {
    return Status::error(code, message);
}

uint64_t processToken() {
#if defined(_WIN32)
    return static_cast<uint64_t>(::GetCurrentProcessId());
#else
    return static_cast<uint64_t>(::getpid());
#endif
}

bool captureIdentity(const std::filesystem::path& path, bool directory, uint64_t& first,
                     uint64_t& second) {
#if defined(_WIN32)
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
        (((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) != directory))
        return false;
    const DWORD flags = FILE_FLAG_OPEN_REPARSE_POINT | (directory ? FILE_FLAG_BACKUP_SEMANTICS : 0);
    HANDLE handle = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                OPEN_EXISTING, flags, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return false;
    BY_HANDLE_FILE_INFORMATION info{};
    const bool ok = GetFileInformationByHandle(handle, &info) != 0;
    CloseHandle(handle);
    if (!ok || (!directory && info.nNumberOfLinks != 1))
        return false;
    first = info.dwVolumeSerialNumber;
    second = (static_cast<uint64_t>(info.nFileIndexHigh) << 32U) | info.nFileIndexLow;
    return true;
#else
    struct stat attributes{};
    if (::lstat(path.c_str(), &attributes) != 0)
        return false;
    if (directory ? !S_ISDIR(attributes.st_mode) : !S_ISREG(attributes.st_mode))
        return false;
    if (!directory && attributes.st_nlink != 1)
        return false;
    first = static_cast<uint64_t>(attributes.st_dev);
    second = static_cast<uint64_t>(attributes.st_ino);
    return true;
#endif
}

bool createPrivateDirectory(const std::filesystem::path& path) {
#if defined(_WIN32)
    return CreateDirectoryW(path.c_str(), nullptr) != 0;
#else
    return ::mkdir(path.c_str(), 0700) == 0;
#endif
}

bool collisionError() {
#if defined(_WIN32)
    const DWORD error = GetLastError();
    return error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS;
#else
    return errno == EEXIST;
#endif
}

bool createExclusiveFile(const std::filesystem::path& path, uint64_t& first, uint64_t& second) {
#if defined(_WIN32)
    HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                FILE_ATTRIBUTE_TEMPORARY, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return false;
    BY_HANDLE_FILE_INFORMATION info{};
    const bool ok = GetFileInformationByHandle(handle, &info) != 0 && info.nNumberOfLinks == 1;
    CloseHandle(handle);
    if (!ok)
        return false;
    first = info.dwVolumeSerialNumber;
    second = (static_cast<uint64_t>(info.nFileIndexHigh) << 32U) | info.nFileIndexLow;
    return true;
#else
    int flags = O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    const int fd = ::open(path.c_str(), flags, 0600);
    if (fd < 0)
        return false;
    struct stat attributes{};
    const bool ok =
        ::fstat(fd, &attributes) == 0 && S_ISREG(attributes.st_mode) && attributes.st_nlink == 1;
    if (ok) {
        first = static_cast<uint64_t>(attributes.st_dev);
        second = static_cast<uint64_t>(attributes.st_ino);
        (void)::fchmod(fd, 0600);
    }
    ::close(fd);
    return ok;
#endif
}

} // namespace

AtomicFilePublisher::~AtomicFilePublisher() {
    abandon();
}

AtomicFilePublisher::AtomicFilePublisher(AtomicFilePublisher&& other) noexcept
    : destinationPath_(std::move(other.destinationPath_)),
      parentDirectory_(std::move(other.parentDirectory_)),
      stagingDirectory_(std::move(other.stagingDirectory_)),
      temporaryPath_(std::move(other.temporaryPath_)), parentIdentityA_(other.parentIdentityA_),
      parentIdentityB_(other.parentIdentityB_), stagingIdentityA_(other.stagingIdentityA_),
      stagingIdentityB_(other.stagingIdentityB_), temporaryIdentityA_(other.temporaryIdentityA_),
      temporaryIdentityB_(other.temporaryIdentityB_) {
    other.destinationPath_.clear();
    other.parentDirectory_.clear();
    other.stagingDirectory_.clear();
    other.temporaryPath_.clear();
    other.parentIdentityA_ = other.parentIdentityB_ = 0;
    other.stagingIdentityA_ = other.stagingIdentityB_ = 0;
    other.temporaryIdentityA_ = other.temporaryIdentityB_ = 0;
}

AtomicFilePublisher& AtomicFilePublisher::operator=(AtomicFilePublisher&& other) noexcept {
    if (this == &other)
        return *this;
    abandon();
    destinationPath_ = std::move(other.destinationPath_);
    parentDirectory_ = std::move(other.parentDirectory_);
    stagingDirectory_ = std::move(other.stagingDirectory_);
    temporaryPath_ = std::move(other.temporaryPath_);
    parentIdentityA_ = other.parentIdentityA_;
    parentIdentityB_ = other.parentIdentityB_;
    stagingIdentityA_ = other.stagingIdentityA_;
    stagingIdentityB_ = other.stagingIdentityB_;
    temporaryIdentityA_ = other.temporaryIdentityA_;
    temporaryIdentityB_ = other.temporaryIdentityB_;
    other.destinationPath_.clear();
    other.parentDirectory_.clear();
    other.stagingDirectory_.clear();
    other.temporaryPath_.clear();
    other.parentIdentityA_ = other.parentIdentityB_ = 0;
    other.stagingIdentityA_ = other.stagingIdentityB_ = 0;
    other.temporaryIdentityA_ = other.temporaryIdentityB_ = 0;
    return *this;
}

Status AtomicFilePublisher::prepare(const std::filesystem::path& destination,
                                    AtomicFilePublisher& out) {
    if (destination.empty() || destination.filename().empty()) {
        return Status::error(StatusCode::InvalidFormat, "atomic file destination is empty");
    }
    std::filesystem::path parent = destination.parent_path();
    if (parent.empty())
        parent = ".";
    std::error_code error;
    std::filesystem::create_directories(parent, error);
    if (error)
        return failure(StatusCode::InternalError,
                       "unable to create atomic file destination directory");
    uint64_t parentA = 0, parentB = 0;
    if (!captureIdentity(parent, true, parentA, parentB))
        return failure(StatusCode::IntegrityFailure,
                       "atomic file destination directory identity is unsafe");

    static std::atomic<uint64_t> sequence{0};
    AtomicFilePublisher publisher;
    for (unsigned attempt = 0; attempt < 64; ++attempt) {
        const uint64_t counter = sequence.fetch_add(1, std::memory_order_relaxed);
        const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
        const std::string name = destination.filename().string() + ".mosaic-atomic." +
                                 std::to_string(processToken()) + "." +
                                 std::to_string(static_cast<long long>(ticks)) + "." +
                                 std::to_string(counter) + ".tmpdir";
        const auto staging = parent / name;
        if (!createPrivateDirectory(staging)) {
            if (collisionError())
                continue;
            return failure(StatusCode::InternalError, "unable to create atomic staging directory");
        }
        uint64_t currentParentA = 0, currentParentB = 0;
        if (!captureIdentity(parent, true, currentParentA, currentParentB) ||
            currentParentA != parentA || currentParentB != parentB) {
            std::filesystem::remove(staging, error);
            return failure(StatusCode::IntegrityFailure,
                           "atomic file destination directory changed during preparation");
        }
        uint64_t stagingA = 0, stagingB = 0;
        if (!captureIdentity(staging, true, stagingA, stagingB)) {
            std::filesystem::remove(staging, error);
            return failure(StatusCode::IntegrityFailure,
                           "atomic staging directory identity is unsafe");
        }
        const auto temporary = staging / "payload";
        uint64_t temporaryA = 0, temporaryB = 0;
        if (!createExclusiveFile(temporary, temporaryA, temporaryB)) {
            std::filesystem::remove(staging, error);
            return failure(StatusCode::InternalError,
                           "unable to create atomic temporary file securely");
        }
        publisher.destinationPath_ = destination;
        publisher.parentDirectory_ = parent;
        publisher.stagingDirectory_ = staging;
        publisher.temporaryPath_ = temporary;
        publisher.parentIdentityA_ = parentA;
        publisher.parentIdentityB_ = parentB;
        publisher.stagingIdentityA_ = stagingA;
        publisher.stagingIdentityB_ = stagingB;
        publisher.temporaryIdentityA_ = temporaryA;
        publisher.temporaryIdentityB_ = temporaryB;
        out = std::move(publisher);
        return Status::ok();
    }
    return failure(StatusCode::ResourceExhausted,
                   "unable to allocate a unique atomic staging directory");
}

Status AtomicFilePublisher::commit() {
    if (!isPrepared()) {
        return Status::error(StatusCode::InvalidFormat, "atomic file publisher is not prepared");
    }
    uint64_t parentA = 0, parentB = 0, stagingA = 0, stagingB = 0, temporaryA = 0, temporaryB = 0;
    if (!captureIdentity(parentDirectory_, true, parentA, parentB) ||
        parentA != parentIdentityA_ || parentB != parentIdentityB_ ||
        !captureIdentity(stagingDirectory_, true, stagingA, stagingB) ||
        stagingA != stagingIdentityA_ || stagingB != stagingIdentityB_ ||
        !captureIdentity(temporaryPath_, false, temporaryA, temporaryB) ||
        temporaryA != temporaryIdentityA_ || temporaryB != temporaryIdentityB_) {
        return failure(StatusCode::IntegrityFailure,
                       "atomic temporary file identity changed before publication");
    }
    std::error_code error;
    std::filesystem::rename(temporaryPath_, destinationPath_, error);
    if (error)
        return failure(StatusCode::InternalError, "unable to publish atomic file");
    std::filesystem::remove(stagingDirectory_, error);
    parentDirectory_.clear();
    stagingDirectory_.clear();
    temporaryPath_.clear();
    destinationPath_.clear();
    parentIdentityA_ = parentIdentityB_ = 0;
    stagingIdentityA_ = stagingIdentityB_ = 0;
    temporaryIdentityA_ = temporaryIdentityB_ = 0;
    return Status::ok();
}

void AtomicFilePublisher::abandon() noexcept {
    uint64_t stagingA = 0, stagingB = 0;
    const bool stagingOwned = !stagingDirectory_.empty() &&
                              captureIdentity(stagingDirectory_, true, stagingA, stagingB) &&
                              stagingA == stagingIdentityA_ && stagingB == stagingIdentityB_;
    if (stagingOwned) {
        // Removing a directory entry does not follow a symlink or modify a
        // hard-link peer, so it is safe even if the payload name was replaced.
        std::error_code ignored;
        if (!temporaryPath_.empty())
            std::filesystem::remove(temporaryPath_, ignored);
        ignored.clear();
        std::filesystem::remove(stagingDirectory_, ignored);
    }
    temporaryPath_.clear();
    stagingDirectory_.clear();
    parentDirectory_.clear();
    destinationPath_.clear();
    parentIdentityA_ = parentIdentityB_ = 0;
    stagingIdentityA_ = stagingIdentityB_ = 0;
    temporaryIdentityA_ = temporaryIdentityB_ = 0;
}

} // namespace mosaic::core
