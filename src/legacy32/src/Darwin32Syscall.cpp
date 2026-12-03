/*
 * Mosaic — legacy iOS ARM32 runtime.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Syscall numbers and ARM32 Darwin ABI behavior were cross-checked against
 * unidbg's ARM32SyscallHandler, Apache-2.0. Host integration is Mosaic-owned.
 */
#include <Darwin32Syscall.h>

#include <AOT32MemoryArena.h>
#include <mosaic/vfs/VirtualFileSystem.h>

#include "host/Legacy32HostServices.h"

#include <array>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <optional>
#include <vector>
#if defined(_WIN32)
#include <sys/stat.h>
#else
#include <sys/stat.h>
#endif

#if defined(__APPLE__)
#include <mach/mach_time.h>
#endif

namespace mosaic::legacy32 {
namespace {

constexpr uint32_t kDarwinSvcImmediate = 0x80;
constexpr uint32_t kCpsrCarry = 1U << 29U;
constexpr size_t kMaximumIoTransfer = 16U * 1024U * 1024U;
constexpr size_t kMaximumPathBytes = 4096;

constexpr int32_t kSysExit = 1;
constexpr int32_t kSysRead = 3;
constexpr int32_t kSysWrite = 4;
constexpr int32_t kSysOpen = 5;
constexpr int32_t kSysClose = 6;
constexpr int32_t kSysGetPid = 20;
constexpr int32_t kSysGetUid = 24;
constexpr int32_t kSysGetEuid = 25;
constexpr int32_t kSysAccess = 33;
constexpr int32_t kSysGetPpid = 39;
constexpr int32_t kSysGetEgid = 43;
constexpr int32_t kSysGetGid = 47;

constexpr int32_t kMachAbsoluteTime = -3;
constexpr int32_t kThreadSelfTrap = -27;
constexpr int32_t kTaskSelfTrap = -28;
constexpr int32_t kHostSelfTrap = -29;
constexpr int32_t kMachMsgTrap = -31;
constexpr int32_t kMachTimebaseInfo = -89;
constexpr uint32_t kKernNotSupported = 0x2e;

constexpr uint32_t kVirtualHostPort = 0x101;
constexpr uint32_t kVirtualTaskPort = 0x102;
constexpr uint32_t kVirtualThreadPort = 0x103;
constexpr uint32_t kVirtualUserId = 501;
constexpr uint32_t kVirtualGroupId = 20;

std::optional<host::OpenOptions> translateDarwinOpenFlags(uint32_t flags, uint32_t mode) {
    host::OpenOptions options;
    switch (flags & 0x3U) {
    case 0:
        options.access = host::OpenAccess::ReadOnly;
        break;
    case 1:
        options.access = host::OpenAccess::WriteOnly;
        break;
    case 2:
        options.access = host::OpenAccess::ReadWrite;
        break;
    default:
        return std::nullopt;
    }
    options.nonBlocking = (flags & 0x00000004U) != 0;
    options.append = (flags & 0x00000008U) != 0;
    options.noFollow = (flags & 0x00000100U) != 0;
    options.create = (flags & 0x00000200U) != 0;
    options.truncate = (flags & 0x00000400U) != 0;
    options.exclusive = (flags & 0x00000800U) != 0;
    options.mode = mode;
    return options;
}

uint64_t monotonicTicks() {
#if defined(__APPLE__)
    return mach_absolute_time();
#else
    return static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
#endif
}

std::pair<uint32_t, uint32_t> timebase() {
#if defined(__APPLE__)
    mach_timebase_info_data_t info{};
    if (mach_timebase_info(&info) == KERN_SUCCESS && info.denom != 0) {
        return {info.numer, info.denom};
    }
#endif
    return {1, 1};
}

bool isSecureRandomDevice(std::string_view path) {
    return path == "/dev/urandom" || path == "/dev/random";
}

} // namespace

Darwin32SyscallDispatcher::Darwin32SyscallDispatcher(GuestAddressSpace& memory,
                                                     const vfs::VirtualFileSystem& vfs)
    : sparseMemory_(&memory), vfs_(vfs) {
}

Darwin32SyscallDispatcher::Darwin32SyscallDispatcher(AOT32MemoryArena& memory,
                                                     const vfs::VirtualFileSystem& vfs)
    : directMemory_(&memory), vfs_(vfs) {
}

Darwin32SyscallDispatcher::~Darwin32SyscallDispatcher() {
    for (const auto& [guestFd, descriptor] : fileDescriptors_) {
        (void)guestFd;
        if (descriptor.kind == DescriptorKind::HostFile && descriptor.hostFd >= 0)
            host::closeFile(descriptor.hostFd);
    }
}

core::Status Darwin32SyscallDispatcher::memoryRead(uint32_t address, std::span<uint8_t> out) const {
    if (directMemory_ != nullptr)
        return directMemory_->read(address, out);
    if (sparseMemory_ != nullptr)
        return sparseMemory_->read(address, out);
    return core::Status::error(core::StatusCode::InternalError,
                               "Darwin32 syscall dispatcher has no guest-memory backing");
}

core::Status Darwin32SyscallDispatcher::memoryWrite(uint32_t address,
                                                    std::span<const uint8_t> data) {
    if (directMemory_ != nullptr)
        return directMemory_->write(address, data);
    if (sparseMemory_ != nullptr)
        return sparseMemory_->write(address, data);
    return core::Status::error(core::StatusCode::InternalError,
                               "Darwin32 syscall dispatcher has no guest-memory backing");
}

core::Status Darwin32SyscallDispatcher::memoryReadCString(uint32_t address, size_t maximumBytes,
                                                          std::string& out) const {
    if (directMemory_ != nullptr) {
        return directMemory_->readCString(address, maximumBytes, out);
    }
    if (sparseMemory_ != nullptr) {
        return sparseMemory_->readCString(address, maximumBytes, out);
    }
    return core::Status::error(core::StatusCode::InternalError,
                               "Darwin32 syscall dispatcher has no guest-memory backing");
}

core::Status Darwin32SyscallDispatcher::memoryValidate(uint32_t address, size_t size,
                                                       MemoryAccess access) const {
    if (directMemory_ != nullptr)
        return directMemory_->validate(address, size, access);
    if (sparseMemory_ != nullptr)
        return sparseMemory_->validate(address, size, access);
    return core::Status::error(core::StatusCode::InternalError,
                               "Darwin32 syscall dispatcher has no guest-memory backing");
}

void Darwin32SyscallDispatcher::setSuccess(Arm32State& state, uint32_t value, uint32_t second) {
    state.r[0] = value;
    state.r[1] = second;
    state.cpsr &= ~kCpsrCarry;
}

void Darwin32SyscallDispatcher::setError(Arm32State& state, int errorNumber) {
    state.r[0] = static_cast<uint32_t>(errorNumber > 0 ? errorNumber : EIO);
    state.r[1] = 0;
    state.cpsr |= kCpsrCarry;
}

int Darwin32SyscallDispatcher::allocateGuestFd(Descriptor descriptor) {
    while (fileDescriptors_.contains(nextGuestFd_)) {
        if (nextGuestFd_ == std::numeric_limits<int>::max())
            return -1;
        ++nextGuestFd_;
    }
    const int guestFd = nextGuestFd_++;
    fileDescriptors_.emplace(guestFd, descriptor);
    return guestFd;
}

const Darwin32SyscallDispatcher::Descriptor*
Darwin32SyscallDispatcher::descriptorForGuest(int guestFd) const {
    const auto it = fileDescriptors_.find(guestFd);
    return it == fileDescriptors_.end() ? nullptr : &it->second;
}

void Darwin32SyscallDispatcher::closeGuestFd(int guestFd) {
    auto it = fileDescriptors_.find(guestFd);
    if (it == fileDescriptors_.end())
        return;
    if (it->second.kind == DescriptorKind::HostFile && it->second.hostFd >= 0)
        host::closeFile(it->second.hostFd);
    fileDescriptors_.erase(it);
}

core::Status Darwin32SyscallDispatcher::openFile(std::string_view guestPath, uint32_t darwinFlags,
                                                 uint32_t mode, int& guestFd, int& errorNumber) {
    guestFd = -1;
    errorNumber = 0;
    const auto options = translateDarwinOpenFlags(darwinFlags, mode);
    if (!options.has_value()) {
        errorNumber = EINVAL;
        return core::Status::ok();
    }

    const auto normalized = normalizeGuestPath(guestPath);
    if (!normalized.has_value()) {
        errorNumber = EINVAL;
        return core::Status::ok();
    }

    if (isSecureRandomDevice(*normalized)) {
        if (options->access != host::OpenAccess::ReadOnly) {
            errorNumber = EACCES;
            return core::Status::ok();
        }
        guestFd = allocateGuestFd(Descriptor{DescriptorKind::SecureRandom, -1});
        if (guestFd < 0)
            errorNumber = EMFILE;
        return core::Status::ok();
    }

    auto resolved = vfs_.resolve(*normalized);
    if (!resolved.has_value()) {
        if (const char* trace = std::getenv("MOSAIC_LEGACY32_TRACE");
            trace != nullptr && trace[0] != '\0' && trace[0] != '0') {
            std::fprintf(stderr, "[legacy32-vfs] open guest=%.*s -> UNMOUNTED flags=0x%x\n",
                         static_cast<int>(normalized->size()), normalized->data(), darwinFlags);
        }
        errorNumber = ENOENT;
        return core::Status::ok();
    }
    const int hostFd = host::openFile(*resolved, *options);
    if (hostFd < 0) {
        errorNumber = errno;
        if (const char* trace = std::getenv("MOSAIC_LEGACY32_TRACE");
            trace != nullptr && trace[0] != '\0' && trace[0] != '0') {
            std::fprintf(stderr, "[legacy32-vfs] open guest=%.*s host=%s flags=0x%x errno=%d\n",
                         static_cast<int>(normalized->size()), normalized->data(), resolved->c_str(),
                         darwinFlags, errorNumber);
        }
        return core::Status::ok();
    }
    if (const char* trace = std::getenv("MOSAIC_LEGACY32_TRACE");
        trace != nullptr && trace[0] != '\0' && trace[0] != '0') {
        std::fprintf(stderr, "[legacy32-vfs] open guest=%.*s host=%s flags=0x%x -> fd=%d\n",
                     static_cast<int>(normalized->size()), normalized->data(), resolved->c_str(),
                     darwinFlags, hostFd);
    }
    guestFd = allocateGuestFd(Descriptor{DescriptorKind::HostFile, hostFd});
    if (guestFd < 0) {
        host::closeFile(hostFd);
        errorNumber = EMFILE;
    }
    return core::Status::ok();
}

core::Status Darwin32SyscallDispatcher::readFile(int guestFd, std::span<uint8_t> out,
                                                 size_t& transferred, int& errorNumber) {
    transferred = 0;
    errorNumber = 0;
    if (guestFd >= 0 && guestFd <= 2) {
        const std::ptrdiff_t count = host::readFile(guestFd, out.data(), out.size());
        if (count < 0) {
            errorNumber = errno;
            return core::Status::ok();
        }
        transferred = static_cast<size_t>(count);
        return core::Status::ok();
    }
    const Descriptor* descriptor = descriptorForGuest(guestFd);
    if (descriptor == nullptr) {
        errorNumber = EBADF;
        return core::Status::ok();
    }
    if (descriptor->kind == DescriptorKind::SecureRandom) {
        if (!host::secureRandomBytes(out)) {
            errorNumber = EIO;
            return core::Status::ok();
        }
        transferred = out.size();
        return core::Status::ok();
    }
    const std::ptrdiff_t count = host::readFile(descriptor->hostFd, out.data(), out.size());
    if (count < 0) {
        errorNumber = errno;
        return core::Status::ok();
    }
    transferred = static_cast<size_t>(count);
    return core::Status::ok();
}

core::Status Darwin32SyscallDispatcher::writeFile(int guestFd, std::span<const uint8_t> data,
                                                  size_t& transferred, int& errorNumber) {
    transferred = 0;
    errorNumber = 0;
    if (guestFd >= 0 && guestFd <= 2) {
        const std::ptrdiff_t count = host::writeFile(guestFd, data.data(), data.size());
        if (count < 0) {
            errorNumber = errno;
            return core::Status::ok();
        }
        transferred = static_cast<size_t>(count);
        return core::Status::ok();
    }
    const Descriptor* descriptor = descriptorForGuest(guestFd);
    if (descriptor == nullptr) {
        errorNumber = EBADF;
        return core::Status::ok();
    }
    if (descriptor->kind == DescriptorKind::SecureRandom) {
        errorNumber = EBADF;
        return core::Status::ok();
    }
    const std::ptrdiff_t count = host::writeFile(descriptor->hostFd, data.data(), data.size());
    if (count < 0) {
        errorNumber = errno;
        return core::Status::ok();
    }
    transferred = static_cast<size_t>(count);
    return core::Status::ok();
}

core::Status Darwin32SyscallDispatcher::seekFile(
    int guestFd, int64_t offset, int whence, int64_t& position, int& errorNumber) {
    position = -1;
    errorNumber = 0;
    const Descriptor* descriptor = descriptorForGuest(guestFd);
    if (descriptor == nullptr) {
        errorNumber = EBADF;
        return core::Status::ok();
    }
    if (descriptor->kind != DescriptorKind::HostFile) {
        errorNumber = ESPIPE;
        return core::Status::ok();
    }
    const int64_t result = host::seekFile(descriptor->hostFd, offset, whence);
    if (result < 0) {
        errorNumber = errno;
        return core::Status::ok();
    }
    position = result;
    return core::Status::ok();
}

std::optional<std::string>
Darwin32SyscallDispatcher::normalizeGuestPath(std::string_view guestPath) const {
    if (guestPath.empty() || guestPath.find('\0') != std::string_view::npos)
        return std::nullopt;
    std::filesystem::path path{std::string(guestPath)};
    if (!path.is_absolute())
        path = std::filesystem::path(workingDirectory_) / path;
    path = path.lexically_normal();
    const std::string normalized = path.generic_string();
    if (normalized.empty() || normalized.front() != '/')
        return std::nullopt;
    return normalized;
}

std::optional<std::string>
Darwin32SyscallDispatcher::resolveGuestPath(std::string_view guestPath) const {
    const auto normalized = normalizeGuestPath(guestPath);
    return normalized.has_value() ? vfs_.resolve(*normalized) : std::nullopt;
}

core::Status Darwin32SyscallDispatcher::changeWorkingDirectory(
    std::string_view guestPath, int& errorNumber) {
    errorNumber = 0;
    const auto normalized = normalizeGuestPath(guestPath);
    if (!normalized.has_value()) {
        errorNumber = EINVAL;
        return core::Status::ok();
    }
    const auto resolved = vfs_.resolve(*normalized);
    if (!resolved.has_value()) {
        errorNumber = ENOENT;
        return core::Status::ok();
    }
    std::error_code ec;
    if (!std::filesystem::exists(*resolved, ec)) {
        errorNumber = ec ? EIO : ENOENT;
        return core::Status::ok();
    }
    if (!std::filesystem::is_directory(*resolved, ec)) {
        errorNumber = ec ? EIO : ENOTDIR;
        return core::Status::ok();
    }
    workingDirectory_ = *normalized;
    return core::Status::ok();
}

core::Status Darwin32SyscallDispatcher::makeDirectory(
    std::string_view guestPath, uint32_t mode, int& errorNumber) {
    errorNumber = 0;
    const auto normalized = normalizeGuestPath(guestPath);
    if (!normalized.has_value()) {
        errorNumber = EINVAL;
        return core::Status::ok();
    }
    const auto resolved = vfs_.resolve(*normalized);
    if (!resolved.has_value()) {
        errorNumber = ENOENT;
        return core::Status::ok();
    }
    std::error_code ec;
    if (std::filesystem::exists(*resolved, ec)) {
        errorNumber = ec ? EIO : EEXIST;
        return core::Status::ok();
    }
    if (!std::filesystem::create_directory(*resolved, ec)) {
        errorNumber = ec ? ec.value() : EIO;
        return core::Status::ok();
    }
    // Respect the guest's POSIX permission intent without allowing it to widen
    // access beyond the host user's sandbox ownership.
    const auto perms = static_cast<std::filesystem::perms>(mode & 0777U);
    std::filesystem::permissions(*resolved, perms, std::filesystem::perm_options::replace, ec);
    if (ec) {
        std::filesystem::remove(*resolved, ec);
        errorNumber = EACCES;
    }
    return core::Status::ok();
}

namespace {
void fillMetadataFromHostStat(const struct stat& st, DarwinFileMetadata& out) {
    out = {};
#if defined(S_ISREG)
    if (S_ISREG(st.st_mode)) out.kind = DarwinFileMetadata::Kind::Regular;
    else if (S_ISDIR(st.st_mode)) out.kind = DarwinFileMetadata::Kind::Directory;
#ifdef S_ISLNK
    else if (S_ISLNK(st.st_mode)) out.kind = DarwinFileMetadata::Kind::Symlink;
#endif
#ifdef S_ISCHR
    else if (S_ISCHR(st.st_mode)) out.kind = DarwinFileMetadata::Kind::Character;
#endif
#ifdef S_ISBLK
    else if (S_ISBLK(st.st_mode)) out.kind = DarwinFileMetadata::Kind::Block;
#endif
#ifdef S_ISFIFO
    else if (S_ISFIFO(st.st_mode)) out.kind = DarwinFileMetadata::Kind::Fifo;
#endif
#ifdef S_ISSOCK
    else if (S_ISSOCK(st.st_mode)) out.kind = DarwinFileMetadata::Kind::Socket;
#endif
#endif
    out.permissions = static_cast<uint32_t>(st.st_mode) & 07777U;
    out.device = static_cast<uint64_t>(st.st_dev);
    out.inode = static_cast<uint64_t>(st.st_ino);
    out.links = static_cast<uint32_t>(st.st_nlink);
    out.uid = static_cast<uint32_t>(st.st_uid);
    out.gid = static_cast<uint32_t>(st.st_gid);
    out.rdevice = static_cast<uint64_t>(st.st_rdev);
    out.size = st.st_size < 0 ? 0U : static_cast<uint64_t>(st.st_size);
#if defined(_WIN32)
    // MSVC's struct stat has no allocation-unit fields. Report the Darwin
    // 512-byte accounting unit derived from the file size instead.
    out.blocks = (out.size + 511U) / 512U;
    out.blockSize = 512U;
#else
    out.blocks = st.st_blocks < 0 ? 0U : static_cast<uint64_t>(st.st_blocks);
    out.blockSize = static_cast<uint32_t>(st.st_blksize);
#endif
#if defined(__APPLE__)
    out.accessSeconds = st.st_atimespec.tv_sec; out.accessNanos = static_cast<int32_t>(st.st_atimespec.tv_nsec);
    out.modifySeconds = st.st_mtimespec.tv_sec; out.modifyNanos = static_cast<int32_t>(st.st_mtimespec.tv_nsec);
    out.changeSeconds = st.st_ctimespec.tv_sec; out.changeNanos = static_cast<int32_t>(st.st_ctimespec.tv_nsec);
    out.birthSeconds = st.st_birthtimespec.tv_sec; out.birthNanos = static_cast<int32_t>(st.st_birthtimespec.tv_nsec);
    out.flags = static_cast<uint32_t>(st.st_flags); out.generation = static_cast<uint32_t>(st.st_gen);
#elif defined(__linux__)
    out.accessSeconds = st.st_atim.tv_sec; out.accessNanos = static_cast<int32_t>(st.st_atim.tv_nsec);
    out.modifySeconds = st.st_mtim.tv_sec; out.modifyNanos = static_cast<int32_t>(st.st_mtim.tv_nsec);
    out.changeSeconds = st.st_ctim.tv_sec; out.changeNanos = static_cast<int32_t>(st.st_ctim.tv_nsec);
#else
    out.accessSeconds = st.st_atime; out.modifySeconds = st.st_mtime; out.changeSeconds = st.st_ctime;
#endif
}
}

core::Status Darwin32SyscallDispatcher::statPath(std::string_view guestPath, DarwinFileMetadata& metadata, int& errorNumber) const {
    metadata = {}; errorNumber = 0;
    const auto resolved = resolveGuestPath(guestPath);
    if (!resolved) { errorNumber = ENOENT; return core::Status::ok(); }
    struct stat st{};
    if (::stat(resolved->c_str(), &st) != 0) { errorNumber = errno; return core::Status::ok(); }
    fillMetadataFromHostStat(st, metadata); return core::Status::ok();
}

core::Status Darwin32SyscallDispatcher::statFile(int guestFd, DarwinFileMetadata& metadata, int& errorNumber) const {
    metadata = {}; errorNumber = 0;
    const Descriptor* descriptor = descriptorForGuest(guestFd);
    if (descriptor == nullptr || descriptor->kind != DescriptorKind::HostFile) { errorNumber = EBADF; return core::Status::ok(); }
    struct stat st{};
    if (::fstat(descriptor->hostFd, &st) != 0) { errorNumber = errno; return core::Status::ok(); }
    fillMetadataFromHostStat(st, metadata); return core::Status::ok();
}

std::optional<std::string>
Darwin32SyscallDispatcher::virtualizeHostPath(std::string_view hostPath) const {
    return vfs_.virtualize(hostPath);
}

core::Status Darwin32SyscallDispatcher::closeFile(int guestFd, int& errorNumber) {
    errorNumber = 0;
    if (guestFd >= 0 && guestFd <= 2)
        return core::Status::ok();
    if (descriptorForGuest(guestFd) == nullptr) {
        errorNumber = EBADF;
        return core::Status::ok();
    }
    closeGuestFd(guestFd);
    return core::Status::ok();
}

core::Status Darwin32SyscallDispatcher::dispatch(Arm32State& state, uint32_t svcImmediate,
                                                 SyscallOutcome& outcome) {
    outcome = {};
    if (svcImmediate != 0 && svcImmediate != kDarwinSvcImmediate) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "unrecognized ARM32 SVC immediate");
    }

    const int32_t number = state.syscallNumber();
    if (number < 0)
        return dispatchMachTrap(state, number, outcome);
    return dispatchBsd(state, number, outcome);
}

core::Status Darwin32SyscallDispatcher::dispatchBsd(Arm32State& state, int32_t number,
                                                    SyscallOutcome& outcome) {
    outcome.handled = true;
    switch (number) {
    case kSysExit:
        outcome.stopRequested = true;
        outcome.exitCode = static_cast<int32_t>(state.r[0]);
        setSuccess(state, 0);
        return core::Status::ok();
    case kSysRead:
        return sysRead(state);
    case kSysWrite:
        return sysWrite(state);
    case kSysOpen:
        return sysOpen(state);
    case kSysClose:
        return sysClose(state);
    case kSysGetPid:
        setSuccess(state, host::processId());
        return core::Status::ok();
    case kSysGetPpid:
        setSuccess(state, host::parentProcessId());
        return core::Status::ok();
    case kSysGetUid:
        setSuccess(state, host::userId().value_or(kVirtualUserId));
        return core::Status::ok();
    case kSysGetEuid:
        setSuccess(state, host::effectiveUserId().value_or(kVirtualUserId));
        return core::Status::ok();
    case kSysGetGid:
        setSuccess(state, host::groupId().value_or(kVirtualGroupId));
        return core::Status::ok();
    case kSysGetEgid:
        setSuccess(state, host::effectiveGroupId().value_or(kVirtualGroupId));
        return core::Status::ok();
    case kSysAccess:
        return sysAccess(state);
    default:
        outcome.handled = false;
        setError(state, ENOSYS);
        return core::Status::ok();
    }
}

core::Status Darwin32SyscallDispatcher::dispatchMachTrap(Arm32State& state, int32_t number,
                                                         SyscallOutcome& outcome) {
    outcome.handled = true;
    switch (number) {
    case kMachAbsoluteTime: {
        const uint64_t ticks = monotonicTicks();
        setSuccess(state, static_cast<uint32_t>(ticks), static_cast<uint32_t>(ticks >> 32U));
        return core::Status::ok();
    }
    case kHostSelfTrap:
        setSuccess(state, kVirtualHostPort);
        return core::Status::ok();
    case kTaskSelfTrap:
        setSuccess(state, kVirtualTaskPort);
        return core::Status::ok();
    case kThreadSelfTrap:
        setSuccess(state, kVirtualThreadPort);
        return core::Status::ok();
    case kMachTimebaseInfo: {
        const uint32_t destination = state.r[0];
        const auto [numer, denom] = timebase();
        const std::array<uint8_t, 8> bytes = {
            static_cast<uint8_t>(numer),        static_cast<uint8_t>(numer >> 8U),
            static_cast<uint8_t>(numer >> 16U), static_cast<uint8_t>(numer >> 24U),
            static_cast<uint8_t>(denom),        static_cast<uint8_t>(denom >> 8U),
            static_cast<uint8_t>(denom >> 16U), static_cast<uint8_t>(denom >> 24U)};
        auto status = memoryWrite(destination, bytes);
        if (!status) {
            setSuccess(state, kKernNotSupported);
            return core::Status::ok();
        }
        setSuccess(state, 0);
        return core::Status::ok();
    }
    case kMachMsgTrap:
        // The port namespace remains virtual. A later milestone routes
        // validated messages through Mosaic's XPC/Mach service boundary.
        setSuccess(state, kKernNotSupported);
        return core::Status::ok();
    default:
        outcome.handled = false;
        setSuccess(state, kKernNotSupported);
        return core::Status::ok();
    }
}

core::Status Darwin32SyscallDispatcher::sysRead(Arm32State& state) {
    const int guestFd = static_cast<int>(state.r[0]);
    const uint32_t guestAddress = state.r[1];
    const size_t requested = state.r[2];
    if (requested > kMaximumIoTransfer) {
        setError(state, EINVAL);
        return core::Status::ok();
    }
    if (requested == 0) {
        setSuccess(state, 0);
        return core::Status::ok();
    }
    if (!memoryValidate(guestAddress, requested, MemoryAccess::Write)) {
        setError(state, EFAULT);
        return core::Status::ok();
    }

    std::vector<uint8_t> buffer;
    try {
        buffer.resize(requested);
    } catch (...) {
        setError(state, ENOMEM);
        return core::Status::ok();
    }
    size_t transferred = 0;
    int errorNumber = 0;
    auto status = readFile(guestFd, buffer, transferred, errorNumber);
    if (!status)
        return status;
    if (errorNumber != 0) {
        setError(state, errorNumber);
        return core::Status::ok();
    }
    if (transferred > 0) {
        status = memoryWrite(guestAddress, std::span<const uint8_t>(buffer.data(), transferred));
        if (!status) {
            setError(state, EFAULT);
            return core::Status::ok();
        }
    }
    setSuccess(state, static_cast<uint32_t>(transferred));
    return core::Status::ok();
}

core::Status Darwin32SyscallDispatcher::sysWrite(Arm32State& state) {
    const int guestFd = static_cast<int>(state.r[0]);
    const uint32_t guestAddress = state.r[1];
    const size_t requested = state.r[2];
    if (requested > kMaximumIoTransfer) {
        setError(state, EINVAL);
        return core::Status::ok();
    }
    if (requested == 0) {
        setSuccess(state, 0);
        return core::Status::ok();
    }

    std::vector<uint8_t> buffer;
    try {
        buffer.resize(requested);
    } catch (...) {
        setError(state, ENOMEM);
        return core::Status::ok();
    }
    auto status = memoryRead(guestAddress, buffer);
    if (!status) {
        setError(state, EFAULT);
        return core::Status::ok();
    }
    size_t transferred = 0;
    int errorNumber = 0;
    status = writeFile(guestFd, buffer, transferred, errorNumber);
    if (!status)
        return status;
    if (errorNumber != 0) {
        setError(state, errorNumber);
        return core::Status::ok();
    }
    setSuccess(state, static_cast<uint32_t>(transferred));
    return core::Status::ok();
}

core::Status Darwin32SyscallDispatcher::sysOpen(Arm32State& state) {
    std::string guestPath;
    auto status = memoryReadCString(state.r[0], kMaximumPathBytes, guestPath);
    if (!status) {
        setError(state, EFAULT);
        return core::Status::ok();
    }
    int guestFd = -1, errorNumber = 0;
    status = openFile(guestPath, state.r[1], state.r[2], guestFd, errorNumber);
    if (!status)
        return status;
    if (errorNumber != 0)
        setError(state, errorNumber);
    else
        setSuccess(state, static_cast<uint32_t>(guestFd));
    return core::Status::ok();
}

core::Status Darwin32SyscallDispatcher::sysClose(Arm32State& state) {
    int errorNumber = 0;
    auto status = closeFile(static_cast<int>(state.r[0]), errorNumber);
    if (!status)
        return status;
    if (errorNumber != 0)
        setError(state, errorNumber);
    else
        setSuccess(state, 0);
    return core::Status::ok();
}

core::Status Darwin32SyscallDispatcher::sysAccess(Arm32State& state) {
    std::string guestPath;
    auto status = memoryReadCString(state.r[0], kMaximumPathBytes, guestPath);
    if (!status) {
        setError(state, EFAULT);
        return core::Status::ok();
    }
    if (isSecureRandomDevice(guestPath)) {
        const int mode = static_cast<int>(state.r[1]);
        if ((mode & 0x3) != 0)
            setError(state, EACCES);
        else
            setSuccess(state, 0);
        return core::Status::ok();
    }
    auto resolved = vfs_.resolve(guestPath);
    if (!resolved.has_value()) {
        setError(state, ENOENT);
        return core::Status::ok();
    }
    const int result = host::accessPath(*resolved, static_cast<int>(state.r[1]));
    if (result != 0) {
        setError(state, errno);
        return core::Status::ok();
    }
    setSuccess(state, 0);
    return core::Status::ok();
}

} // namespace mosaic::legacy32
