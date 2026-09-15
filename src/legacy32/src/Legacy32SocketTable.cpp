#include <Legacy32SocketTable.h>

#include <AOT32MemoryArena.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <limits>

#if defined(__APPLE__)
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace mosaic::legacy32 {
namespace {

constexpr uint32_t kMaximumSocketBuffer = 64U * 1024U * 1024U;
constexpr int32_t kGuestDescriptorEndExclusive = 0x70000000;

#if !defined(__APPLE__)
core::Status unsupportedHost() {
    return core::Status::error(core::StatusCode::Unsupported,
                               "Legacy32 socket recipes require a Darwin host adapter");
}
#endif

} // namespace

Legacy32SocketTable::~Legacy32SocketTable() {
#if defined(__APPLE__)
    for (const auto& [guest, host] : sockets_) {
        (void)guest;
        (void)::close(host);
    }
#endif
}

int Legacy32SocketTable::hostDescriptor(int32_t guestDescriptor) const noexcept {
    const auto found = sockets_.find(guestDescriptor);
    return found == sockets_.end() ? -1 : found->second;
}

int32_t Legacy32SocketTable::allocateGuestDescriptor() {
    while (nextGuestDescriptor_ < kGuestDescriptorEndExclusive &&
           sockets_.contains(nextGuestDescriptor_)) {
        ++nextGuestDescriptor_;
    }
    if (nextGuestDescriptor_ >= kGuestDescriptorEndExclusive)
        return -1;
    return nextGuestDescriptor_++;
}

core::Status Legacy32SocketTable::create(int domain, int type, int protocol,
                                         int32_t& guestDescriptor) {
    guestDescriptor = -1;
#if !defined(__APPLE__)
    (void)domain;
    (void)type;
    (void)protocol;
    return unsupportedHost();
#else
    const int host = ::socket(domain, type, protocol);
    if (host < 0) {
        lastErrno_ = errno;
        return core::Status::ok();
    }
    const int32_t guest = allocateGuestDescriptor();
    if (guest < 0) {
        (void)::close(host);
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "Legacy32 virtual socket descriptor range is exhausted");
    }
    sockets_.emplace(guest, host);
    lastErrno_ = 0;
    guestDescriptor = guest;
    return core::Status::ok();
#endif
}

core::Status Legacy32SocketTable::connect(int32_t guestDescriptor, uint32_t guestAddress,
                                          uint32_t addressLength, int32_t& result) {
    result = -1;
#if !defined(__APPLE__)
    (void)guestDescriptor;
    (void)guestAddress;
    (void)addressLength;
    return unsupportedHost();
#else
    const int host = hostDescriptor(guestDescriptor);
    if (host < 0) {
        lastErrno_ = EBADF;
        return core::Status::ok();
    }
    if (addressLength < 2U || addressLength > sizeof(sockaddr_storage)) {
        lastErrno_ = EINVAL;
        return core::Status::ok();
    }
    auto status = memory_.validate(guestAddress, addressLength, MemoryAccess::Read);
    if (!status)
        return status;

    sockaddr_storage storage{};
    status = memory_.read(guestAddress,
                          std::span<uint8_t>(reinterpret_cast<uint8_t*>(&storage), addressLength));
    if (!status)
        return status;
    result = ::connect(host, reinterpret_cast<const sockaddr*>(&storage),
                       static_cast<socklen_t>(addressLength));
    lastErrno_ = result < 0 ? errno : 0;
    return core::Status::ok();
#endif
}

core::Status Legacy32SocketTable::send(int32_t guestDescriptor, uint32_t guestBuffer,
                                       uint32_t length, int flags, int32_t& result) {
    result = -1;
#if !defined(__APPLE__)
    (void)guestDescriptor;
    (void)guestBuffer;
    (void)length;
    (void)flags;
    return unsupportedHost();
#else
    const int host = hostDescriptor(guestDescriptor);
    if (host < 0) {
        lastErrno_ = EBADF;
        return core::Status::ok();
    }
    if (length > kMaximumSocketBuffer) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "Legacy32 socket send exceeds safety limit");
    }
    if (length != 0U) {
        auto status = memory_.validate(guestBuffer, length, MemoryAccess::Read);
        if (!status)
            return status;
    }
    const ssize_t count =
        ::send(host, memory_.base() + guestBuffer, static_cast<size_t>(length), flags);
    if (count > std::numeric_limits<int32_t>::max()) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Legacy32 socket send result exceeds ARM32 ssize_t range");
    }
    result = static_cast<int32_t>(count);
    lastErrno_ = count < 0 ? errno : 0;
    return core::Status::ok();
#endif
}

core::Status Legacy32SocketTable::receive(int32_t guestDescriptor, uint32_t guestBuffer,
                                          uint32_t length, int flags, int32_t& result) {
    result = -1;
#if !defined(__APPLE__)
    (void)guestDescriptor;
    (void)guestBuffer;
    (void)length;
    (void)flags;
    return unsupportedHost();
#else
    const int host = hostDescriptor(guestDescriptor);
    if (host < 0) {
        lastErrno_ = EBADF;
        return core::Status::ok();
    }
    if (length > kMaximumSocketBuffer) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "Legacy32 socket receive exceeds safety limit");
    }
    if (length != 0U) {
        auto status = memory_.validate(guestBuffer, length, MemoryAccess::Write);
        if (!status)
            return status;
    }
    const ssize_t count =
        ::recv(host, memory_.base() + guestBuffer, static_cast<size_t>(length), flags);
    if (count > std::numeric_limits<int32_t>::max()) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Legacy32 socket receive result exceeds ARM32 ssize_t range");
    }
    result = static_cast<int32_t>(count);
    lastErrno_ = count < 0 ? errno : 0;
    return core::Status::ok();
#endif
}

core::Status Legacy32SocketTable::setOption(int32_t guestDescriptor, int level, int option,
                                            uint32_t guestValue, uint32_t valueLength,
                                            int32_t& result) {
    result = -1;
#if !defined(__APPLE__)
    (void)guestDescriptor;
    (void)level;
    (void)option;
    (void)guestValue;
    (void)valueLength;
    return unsupportedHost();
#else
    const int host = hostDescriptor(guestDescriptor);
    if (host < 0) {
        lastErrno_ = EBADF;
        return core::Status::ok();
    }
    if (valueLength > 64U * 1024U) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "Legacy32 socket option exceeds safety limit");
    }
    if (valueLength != 0U) {
        auto status = memory_.validate(guestValue, valueLength, MemoryAccess::Read);
        if (!status)
            return status;
    }
    const uint8_t emptyOption = 0;
    const void* optionValue = valueLength == 0U
        ? static_cast<const void*>(&emptyOption)
        : static_cast<const void*>(memory_.base() + guestValue);
    result = ::setsockopt(host, level, option, optionValue,
                          static_cast<socklen_t>(valueLength));
    lastErrno_ = result < 0 ? errno : 0;
    return core::Status::ok();
#endif
}

core::Status Legacy32SocketTable::close(int32_t guestDescriptor, int32_t& result) {
    result = -1;
#if !defined(__APPLE__)
    (void)guestDescriptor;
    return unsupportedHost();
#else
    const auto found = sockets_.find(guestDescriptor);
    if (found == sockets_.end()) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Legacy32 fd-close recipe does not own this descriptor");
    }
    const int host = found->second;
    sockets_.erase(found);
    result = ::close(host);
    lastErrno_ = result < 0 ? errno : 0;
    return core::Status::ok();
#endif
}

} // namespace mosaic::legacy32
