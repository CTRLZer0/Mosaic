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
#include <string>
#include <unordered_map>

#include <mosaic/core/Status.h>
#include <mosaic/legacy32/Arm32State.h>
#include <mosaic/legacy32/GuestAddressSpace.h>

namespace mosaic::vfs {
class VirtualFileSystem;
}

namespace mosaic::legacy32 {

struct SyscallOutcome {
    bool handled = false;
    bool stopRequested = false;
    int32_t exitCode = 0;
};

class Darwin32SyscallDispatcher {
public:
    Darwin32SyscallDispatcher(GuestAddressSpace& memory,
                              const vfs::VirtualFileSystem& vfs);
    ~Darwin32SyscallDispatcher();

    Darwin32SyscallDispatcher(const Darwin32SyscallDispatcher&) = delete;
    Darwin32SyscallDispatcher& operator=(const Darwin32SyscallDispatcher&) = delete;

    core::Status dispatch(Arm32State& state, uint32_t svcImmediate,
                          SyscallOutcome& outcome);

private:
    core::Status dispatchBsd(Arm32State& state, int32_t number,
                             SyscallOutcome& outcome);
    core::Status dispatchMachTrap(Arm32State& state, int32_t number,
                                  SyscallOutcome& outcome);

    core::Status sysRead(Arm32State& state);
    core::Status sysWrite(Arm32State& state);
    core::Status sysOpen(Arm32State& state);
    core::Status sysClose(Arm32State& state);
    core::Status sysAccess(Arm32State& state);

    void setSuccess(Arm32State& state, uint32_t value, uint32_t second = 0);
    void setError(Arm32State& state, int errorNumber);

    int allocateGuestFd(int hostFd);
    int hostFdForGuest(int guestFd) const;
    void closeGuestFd(int guestFd);

    GuestAddressSpace& memory_;
    const vfs::VirtualFileSystem& vfs_;
    std::unordered_map<int, int> fileDescriptors_;
    int nextGuestFd_ = 3;
};

}  // namespace mosaic::legacy32
