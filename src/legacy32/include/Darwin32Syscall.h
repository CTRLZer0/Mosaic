/*
 * Mosaic — legacy iOS ARM32 runtime.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Darwin ARM32 syscall/Mach-trap gateway into Mosaic services.
 *
 * Syscall numbering and ARM32 calling-convention behavior were cross-checked
 * against unidbg's ARM32SyscallHandler (Apache-2.0). The implementation below
 * is rewritten around Mosaic's VFS, guest memory and lifecycle boundaries.
 */
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>

#include <Arm32State.h>
#include <GuestAddressSpace.h>
#include <mosaic/core/Status.h>

namespace mosaic::vfs {
class VirtualFileSystem;
}

namespace mosaic::legacy32 {

class AOT32MemoryArena;


struct DarwinFileMetadata {
    enum class Kind : uint8_t { Unknown, Regular, Directory, Symlink, Character, Block, Fifo, Socket };
    Kind kind = Kind::Unknown;
    uint32_t permissions = 0;
    uint64_t device = 0, inode = 0, rdevice = 0, size = 0, blocks = 0;
    uint32_t links = 0, uid = 0, gid = 0, blockSize = 0, flags = 0, generation = 0;
    int64_t accessSeconds = 0, modifySeconds = 0, changeSeconds = 0, birthSeconds = 0;
    int32_t accessNanos = 0, modifyNanos = 0, changeNanos = 0, birthNanos = 0;
};

struct SyscallOutcome {
    bool handled = false;
    bool stopRequested = false;
    int32_t exitCode = 0;
};

class Darwin32SyscallDispatcher {
  public:
    // Preparation/unit-test path backed by sparse guest memory.
    Darwin32SyscallDispatcher(GuestAddressSpace& memory, const vfs::VirtualFileSystem& vfs);

    // Runtime path backed by the exact 4-GiB arena used by translated AOT
    // loads/stores. This prevents syscall/framework services from observing a
    // stale copy of guest RAM after execution begins.
    Darwin32SyscallDispatcher(AOT32MemoryArena& memory, const vfs::VirtualFileSystem& vfs);
    ~Darwin32SyscallDispatcher();

    Darwin32SyscallDispatcher(const Darwin32SyscallDispatcher&) = delete;
    Darwin32SyscallDispatcher& operator=(const Darwin32SyscallDispatcher&) = delete;

    core::Status dispatch(Arm32State& state, uint32_t svcImmediate, SyscallOutcome& outcome);

    // Shared descriptor service for libc/stdio bridges. These methods preserve
    // exactly the same VFS routing and descriptor namespace as BSD syscalls.
    core::Status openFile(std::string_view guestPath, uint32_t darwinFlags, uint32_t mode,
                          int& guestFd, int& errorNumber);
    core::Status readFile(int guestFd, std::span<uint8_t> out, size_t& transferred,
                          int& errorNumber);
    core::Status writeFile(int guestFd, std::span<const uint8_t> data, size_t& transferred,
                           int& errorNumber);
    core::Status closeFile(int guestFd, int& errorNumber);
    core::Status seekFile(int guestFd, int64_t offset, int whence, int64_t& position,
                          int& errorNumber);
    core::Status changeWorkingDirectory(std::string_view guestPath, int& errorNumber);
    core::Status makeDirectory(std::string_view guestPath, uint32_t mode, int& errorNumber);
    core::Status statPath(std::string_view guestPath, DarwinFileMetadata& metadata, int& errorNumber) const;
    core::Status statFile(int guestFd, DarwinFileMetadata& metadata, int& errorNumber) const;
    [[nodiscard]] std::optional<std::string> resolveGuestPath(std::string_view guestPath) const;
    [[nodiscard]] std::optional<std::string> virtualizeHostPath(std::string_view hostPath) const;
    [[nodiscard]] const std::string& workingDirectory() const noexcept { return workingDirectory_; }

  private:
    core::Status dispatchBsd(Arm32State& state, int32_t number, SyscallOutcome& outcome);
    core::Status dispatchMachTrap(Arm32State& state, int32_t number, SyscallOutcome& outcome);

    core::Status sysRead(Arm32State& state);
    core::Status sysWrite(Arm32State& state);
    core::Status sysOpen(Arm32State& state);
    core::Status sysClose(Arm32State& state);
    core::Status sysAccess(Arm32State& state);

    core::Status memoryRead(uint32_t address, std::span<uint8_t> out) const;
    core::Status memoryWrite(uint32_t address, std::span<const uint8_t> data);
    core::Status memoryReadCString(uint32_t address, size_t maximumBytes, std::string& out) const;
    core::Status memoryValidate(uint32_t address, size_t size, MemoryAccess access) const;
    [[nodiscard]] std::optional<std::string> normalizeGuestPath(std::string_view guestPath) const;

    void setSuccess(Arm32State& state, uint32_t value, uint32_t second = 0);
    void setError(Arm32State& state, int errorNumber);

    enum class DescriptorKind : uint8_t { HostFile, SecureRandom };
    struct Descriptor {
        DescriptorKind kind = DescriptorKind::HostFile;
        int hostFd = -1;
    };

    int allocateGuestFd(Descriptor descriptor);
    const Descriptor* descriptorForGuest(int guestFd) const;
    void closeGuestFd(int guestFd);

    GuestAddressSpace* sparseMemory_ = nullptr;
    AOT32MemoryArena* directMemory_ = nullptr;
    const vfs::VirtualFileSystem& vfs_;
    std::unordered_map<int, Descriptor> fileDescriptors_;
    std::string workingDirectory_ = "/";
    int nextGuestFd_ = 3;
};

} // namespace mosaic::legacy32
