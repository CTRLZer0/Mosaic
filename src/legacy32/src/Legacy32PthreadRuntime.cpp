#include <Legacy32PthreadRuntime.h>

#include <AOT32MemoryArena.h>

namespace mosaic::legacy32 {

core::Status Legacy32PthreadRuntime::lockMutex(uint32_t guestMutex, int32_t& result) {
    result = -1;
    if (guestMutex == 0U) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "pthread_mutex_lock received a null guest mutex");
    }
    auto status =
        memory_.validate(guestMutex, sizeof(uint32_t), MemoryAccess::Read | MemoryAccess::Write);
    if (!status)
        return status;
    if (lockedMutexes_.contains(guestMutex)) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "pthread mutex would block the single cooperative guest thread");
    }
    lockedMutexes_.insert(guestMutex);
    result = 0;
    return core::Status::ok();
}
core::Status Legacy32PthreadRuntime::unlockMutex(uint32_t guestMutex, int32_t& result) {
    result = -1;
    if (guestMutex == 0U) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "pthread_mutex_unlock received a null guest mutex");
    }
    auto status =
        memory_.validate(guestMutex, sizeof(uint32_t), MemoryAccess::Read | MemoryAccess::Write);
    if (!status)
        return status;
    if (!lockedMutexes_.erase(guestMutex)) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "pthread_mutex_unlock received an unlocked guest mutex");
    }
    result = 0;
    return core::Status::ok();
}

} // namespace mosaic::legacy32
