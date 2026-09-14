#include <Legacy32BlockRuntime.h>

#include <AOT32MemoryArena.h>
#include <Legacy32GuestHeap.h>

#include <array>
#include <limits>
#include <vector>

namespace mosaic::legacy32 {
namespace {

constexpr uint32_t kBlockFieldIsObject = 3U;
constexpr uint32_t kBlockFieldIsBlock = 7U;
constexpr uint32_t kBlockFieldIsByref = 8U;
constexpr uint32_t kBlockFieldIsWeak = 16U;
constexpr uint32_t kBlockByrefCaller = 128U;
constexpr uint32_t kBlockHasCopyDispose = 1U << 25U;
constexpr uint32_t kBlockRefcountMask = 0x00ffffffU;
constexpr uint32_t kMinimumByrefSize = 16U;
constexpr uint32_t kMaximumByrefSize = 1U * 1024U * 1024U;

bool hasFlag(uint32_t value, uint32_t flag) {
    return (value & flag) == flag;
}

core::Status unsupported(std::string_view message) {
    return core::Status::error(core::StatusCode::Unsupported, message);
}

} // namespace
bool Legacy32BlockRuntime::isConcreteIdentity(std::string_view symbol) noexcept {
    while (!symbol.empty() && symbol.front() == '_')
        symbol.remove_prefix(1);
    return symbol == "NSConcreteGlobalBlock" || symbol == "NSConcreteStackBlock";
}

core::Status Legacy32BlockRuntime::readWord(uint32_t address, uint32_t& value) const {
    std::array<uint8_t, sizeof(uint32_t)> bytes{};
    const auto status = memory_.read(address, bytes);
    if (!status)
        return status;
    value = static_cast<uint32_t>(bytes[0]) | (static_cast<uint32_t>(bytes[1]) << 8U) |
            (static_cast<uint32_t>(bytes[2]) << 16U) | (static_cast<uint32_t>(bytes[3]) << 24U);
    return core::Status::ok();
}

core::Status Legacy32BlockRuntime::writeWord(uint32_t address, uint32_t value) {
    const std::array<uint8_t, sizeof(uint32_t)> bytes{
        static_cast<uint8_t>(value),
        static_cast<uint8_t>(value >> 8U),
        static_cast<uint8_t>(value >> 16U),
        static_cast<uint8_t>(value >> 24U),
    };
    return memory_.write(address, bytes);
}
core::Status Legacy32BlockRuntime::objectAssign(uint32_t destination, uint32_t object,
                                                uint32_t flags) {
    auto status = memory_.validate(destination, sizeof(uint32_t), MemoryAccess::Write);
    if (!status)
        return status;
    if (hasFlag(flags, kBlockFieldIsByref))
        return assignByref(destination, object);
    if (hasFlag(flags, kBlockFieldIsWeak))
        return writeWord(destination, object);
    if (hasFlag(flags, kBlockFieldIsBlock)) {
        return unsupported("Legacy32 block field copy requires block-copy ownership support");
    }
    if (hasFlag(flags, kBlockFieldIsObject) && !hasFlag(flags, kBlockByrefCaller)) {
        return unsupported("Legacy32 block object field copy requires Objective-C retain bridging");
    }
    return writeWord(destination, object);
}

core::Status Legacy32BlockRuntime::objectDispose(uint32_t object, uint32_t flags) {
    if (object == 0U)
        return core::Status::ok();
    if (hasFlag(flags, kBlockFieldIsByref))
        return disposeByref(object);
    if (hasFlag(flags, kBlockFieldIsWeak))
        return core::Status::ok();
    if (hasFlag(flags, kBlockFieldIsBlock)) {
        return unsupported("Legacy32 block field dispose requires block-release ownership support");
    }
    if (hasFlag(flags, kBlockFieldIsObject) && !hasFlag(flags, kBlockByrefCaller)) {
        return unsupported(
            "Legacy32 block object field dispose requires Objective-C release bridging");
    }
    return core::Status::ok();
}
core::Status Legacy32BlockRuntime::assignByref(uint32_t destination, uint32_t object) {
    if (object == 0U)
        return writeWord(destination, 0U);
    auto status = memory_.validate(object, kMinimumByrefSize, MemoryAccess::Read);
    if (!status)
        return status;

    uint32_t forwarding = 0U;
    status = readWord(object + 4U, forwarding);
    if (!status)
        return status;
    if (forwarding == 0U) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Legacy32 byref object has a null forwarding pointer");
    }

    if (forwarding != object) {
        if (!promotedByrefs_.contains(forwarding)) {
            return unsupported("Legacy32 byref forwarding target is not runtime-owned");
        }
        uint32_t flags = 0U;
        status = readWord(forwarding + 8U, flags);
        if (!status)
            return status;
        const uint32_t count = flags & kBlockRefcountMask;
        if (count != kBlockRefcountMask) {
            flags = (flags & ~kBlockRefcountMask) | (count + 1U);
            status = writeWord(forwarding + 8U, flags);
            if (!status)
                return status;
        }
        return writeWord(destination, forwarding);
    }
    uint32_t flags = 0U;
    uint32_t size = 0U;
    status = readWord(object + 8U, flags);
    if (!status)
        return status;
    status = readWord(object + 12U, size);
    if (!status)
        return status;
    if ((flags & kBlockRefcountMask) != 0U) {
        return unsupported("Legacy32 stack byref object has a non-zero reference count");
    }
    if (hasFlag(flags, kBlockHasCopyDispose)) {
        return unsupported(
            "Legacy32 byref promotion requires guest copy/dispose helper scheduling");
    }
    if (size < kMinimumByrefSize || size > kMaximumByrefSize) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Legacy32 byref object size is invalid");
    }
    status = memory_.validate(object, size, MemoryAccess::Read);
    if (!status)
        return status;

    uint32_t heapAddress = 0U;
    status = heap_.allocate(size, heapAddress);
    if (!status)
        return status;
    std::vector<uint8_t> bytes(size);
    status = memory_.read(object, bytes);
    if (!status) {
        (void)heap_.deallocate(heapAddress);
        return status;
    }
    auto putWord = [&](std::size_t offset, uint32_t value) {
        bytes[offset] = static_cast<uint8_t>(value);
        bytes[offset + 1U] = static_cast<uint8_t>(value >> 8U);
        bytes[offset + 2U] = static_cast<uint8_t>(value >> 16U);
        bytes[offset + 3U] = static_cast<uint8_t>(value >> 24U);
    };
    putWord(4U, heapAddress);
    putWord(8U, (flags & ~kBlockRefcountMask) | 2U);
    status = memory_.write(heapAddress, bytes);
    if (!status) {
        (void)heap_.deallocate(heapAddress);
        return status;
    }

    status = writeWord(object + 4U, heapAddress);
    if (!status) {
        (void)heap_.deallocate(heapAddress);
        return status;
    }
    status = writeWord(destination, heapAddress);
    if (!status) {
        (void)writeWord(object + 4U, object);
        (void)heap_.deallocate(heapAddress);
        return status;
    }
    releasedByrefs_.erase(heapAddress);
    promotedByrefs_.insert(heapAddress);
    return core::Status::ok();
}

core::Status Legacy32BlockRuntime::disposeByref(uint32_t object) {
    if (releasedByrefs_.contains(object)) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "Legacy32 byref object was already released");
    }
    auto status = memory_.validate(object, kMinimumByrefSize, MemoryAccess::Read);
    if (!status)
        return status;

    uint32_t forwarding = 0U;
    status = readWord(object + 4U, forwarding);
    if (!status)
        return status;
    if (forwarding == 0U) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Legacy32 byref object has a null forwarding pointer");
    }
    if (forwarding == object && !promotedByrefs_.contains(object))
        return core::Status::ok();
    if (!promotedByrefs_.contains(forwarding)) {
        return unsupported("Legacy32 byref forwarding target is not runtime-owned");
    }

    uint32_t flags = 0U;
    status = readWord(forwarding + 8U, flags);
    if (!status)
        return status;
    const uint32_t count = flags & kBlockRefcountMask;
    if (count == 0U) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Legacy32 promoted byref reference count underflow");
    }
    if (count == kBlockRefcountMask)
        return core::Status::ok();

    const uint32_t next = count - 1U;
    status = writeWord(forwarding + 8U, (flags & ~kBlockRefcountMask) | next);
    if (!status || next != 0U)
        return status;
    if (hasFlag(flags, kBlockHasCopyDispose)) {
        return unsupported("Legacy32 promoted byref dispose requires guest helper scheduling");
    }

    status = heap_.deallocate(forwarding);
    if (!status)
        return status;
    promotedByrefs_.erase(forwarding);
    releasedByrefs_.insert(forwarding);
    return core::Status::ok();
}

} // namespace mosaic::legacy32
