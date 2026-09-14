#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_map>

#include <mosaic/core/Status.h>

namespace mosaic::legacy32 {

class AOT32MemoryArena;

class Legacy32SocketTable final {
  public:
    explicit Legacy32SocketTable(AOT32MemoryArena& memory) : memory_(memory) {}
    ~Legacy32SocketTable();

    Legacy32SocketTable(const Legacy32SocketTable&) = delete;
    Legacy32SocketTable& operator=(const Legacy32SocketTable&) = delete;

    core::Status create(int domain, int type, int protocol, int32_t& guestDescriptor);
    core::Status connect(int32_t guestDescriptor, uint32_t guestAddress, uint32_t addressLength,
                         int32_t& result);
    core::Status send(int32_t guestDescriptor, uint32_t guestBuffer, uint32_t length, int flags,
                      int32_t& result);
    core::Status receive(int32_t guestDescriptor, uint32_t guestBuffer, uint32_t length, int flags,
                         int32_t& result);
    core::Status setOption(int32_t guestDescriptor, int level, int option, uint32_t guestValue,
                           uint32_t valueLength, int32_t& result);
    core::Status close(int32_t guestDescriptor, int32_t& result);

    [[nodiscard]] std::size_t size() const noexcept { return sockets_.size(); }
    [[nodiscard]] bool owns(int32_t guestDescriptor) const noexcept {
        return sockets_.contains(guestDescriptor);
    }
    [[nodiscard]] int lastErrno() const noexcept { return lastErrno_; }

  private:
    int hostDescriptor(int32_t guestDescriptor) const noexcept;
    int32_t allocateGuestDescriptor();

    AOT32MemoryArena& memory_;
    std::unordered_map<int32_t, int> sockets_;
    int32_t nextGuestDescriptor_ = 0x60000000;
    int lastErrno_ = 0;
};

} // namespace mosaic::legacy32
