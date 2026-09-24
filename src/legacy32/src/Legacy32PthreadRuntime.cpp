#include <Legacy32PthreadRuntime.h>

#include <AOT32MemoryArena.h>

#include <cerrno>
#include <limits>

namespace mosaic::legacy32 {
namespace {
core::Status validateWritable(AOT32MemoryArena& memory, uint32_t address,
                              std::string_view operation) {
    if (address == 0U) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   std::string(operation) + " received a null guest object");
    }
    return memory.validate(address, sizeof(uint32_t),
                           MemoryAccess::Read | MemoryAccess::Write);
}
} // namespace

core::Status Legacy32PthreadRuntime::initializeMutex(uint32_t guestMutex,
                                                     uint32_t guestAttributes,
                                                     int32_t& result) {
    result = EINVAL;
    auto status = validateWritable(memory_, guestMutex, "pthread_mutex_init");
    if (!status) return status;
    if (guestAttributes != 0U) {
        status = validateWritable(memory_, guestAttributes, "pthread_mutex_init attributes");
        if (!status) return status;
    }
    initializedMutexes_.insert(guestMutex);
    lockedMutexes_.erase(guestMutex);
    mutexOwners_.erase(guestMutex);
    mutexDepths_.erase(guestMutex);
    mutexTypes_[guestMutex] = guestAttributes != 0U && mutexAttributeTypes_.contains(guestAttributes)
        ? mutexAttributeTypes_.at(guestAttributes) : 0;
    result = 0;
    return core::Status::ok();
}

core::Status Legacy32PthreadRuntime::destroyMutex(uint32_t guestMutex, int32_t& result) {
    result = EINVAL;
    auto status = validateWritable(memory_, guestMutex, "pthread_mutex_destroy");
    if (!status) return status;
    if (lockedMutexes_.contains(guestMutex)) {
        result = EBUSY;
        return core::Status::ok();
    }
    initializedMutexes_.erase(guestMutex);
    mutexTypes_.erase(guestMutex);
    mutexOwners_.erase(guestMutex);
    mutexDepths_.erase(guestMutex);
    result = 0;
    return core::Status::ok();
}

core::Status Legacy32PthreadRuntime::lockMutex(uint32_t guestMutex, int32_t& result,
                                               uint32_t owner) {
    result = EINVAL;
    auto status = validateWritable(memory_, guestMutex, "pthread_mutex_lock");
    if (!status) return status;
    if (owner == 0U) owner = 1U;
    // Darwin permits statically initialized pthread mutex storage. Treat the
    // first valid lock as lazy initialization with the default mutex type.
    if (initializedMutexes_.insert(guestMutex).second)
        mutexTypes_[guestMutex] = 0;
    if (!lockedMutexes_.contains(guestMutex)) {
        lockedMutexes_.insert(guestMutex);
        mutexOwners_[guestMutex] = owner;
        mutexDepths_[guestMutex] = 1U;
        result = 0;
        return core::Status::ok();
    }

    const uint32_t currentOwner = mutexOwners_.contains(guestMutex) ? mutexOwners_.at(guestMutex) : 0U;
    const int32_t type = mutexTypes_.contains(guestMutex) ? mutexTypes_.at(guestMutex) : 0;
    if (currentOwner == owner) {
        // Darwin's PTHREAD_MUTEX_RECURSIVE value is 2 for the historical ARMv7 ABI.
        if (type == 2) {
            auto& depth = mutexDepths_[guestMutex];
            if (depth == std::numeric_limits<uint32_t>::max()) {
                result = EAGAIN;
                return core::Status::ok();
            }
            ++depth;
            result = 0;
            return core::Status::ok();
        }
        // ERRORCHECK mutexes report self-deadlock; normal mutexes would block.
        if (type == 1) {
            result = EDEADLK;
            return core::Status::ok();
        }
    }
    return core::Status::error(core::StatusCode::Unsupported,
                               "pthread mutex would block the cooperative guest thread");
}

core::Status Legacy32PthreadRuntime::unlockMutex(uint32_t guestMutex, int32_t& result,
                                                 uint32_t owner) {
    result = EINVAL;
    auto status = validateWritable(memory_, guestMutex, "pthread_mutex_unlock");
    if (!status) return status;
    if (owner == 0U) owner = 1U;
    if (!lockedMutexes_.contains(guestMutex)) {
        const int32_t type = mutexTypes_.contains(guestMutex) ? mutexTypes_.at(guestMutex) : 0;
        // POSIX leaves unlocking an unlocked NORMAL/default mutex undefined.
        // Historical Darwin libpthread was permissive here, and old iOS apps
        // rely on that behavior. Keep ERRORCHECK/RECURSIVE ownership checks
        // strict while allowing NORMAL/default mutexes to remain unchanged.
        if (type == 1 || type == 2) {
            result = EPERM;
            return core::Status::ok();
        }
        result = 0;
        return core::Status::ok();
    }
    const uint32_t currentOwner = mutexOwners_.contains(guestMutex) ? mutexOwners_.at(guestMutex) : 0U;
    if (currentOwner != 0U && currentOwner != owner) {
        result = EPERM;
        return core::Status::ok();
    }
    auto depthIt = mutexDepths_.find(guestMutex);
    if (depthIt != mutexDepths_.end() && depthIt->second > 1U) {
        --depthIt->second;
        result = 0;
        return core::Status::ok();
    }
    lockedMutexes_.erase(guestMutex);
    mutexOwners_.erase(guestMutex);
    mutexDepths_.erase(guestMutex);
    result = 0;
    return core::Status::ok();
}

core::Status Legacy32PthreadRuntime::initializeMutexAttributes(uint32_t guestAttributes,
                                                               int32_t& result) {
    result = EINVAL;
    auto status = validateWritable(memory_, guestAttributes, "pthread_mutexattr_init");
    if (!status) return status;
    mutexAttributeTypes_[guestAttributes] = 0;
    result = 0;
    return core::Status::ok();
}

core::Status Legacy32PthreadRuntime::setMutexAttributeType(uint32_t guestAttributes,
                                                           int32_t type,
                                                           int32_t& result) {
    result = EINVAL;
    auto status = validateWritable(memory_, guestAttributes, "pthread_mutexattr_settype");
    if (!status) return status;
    if (!mutexAttributeTypes_.contains(guestAttributes))
        mutexAttributeTypes_[guestAttributes] = 0;
    mutexAttributeTypes_[guestAttributes] = type;
    result = 0;
    return core::Status::ok();
}

core::Status Legacy32PthreadRuntime::initializeCondition(uint32_t guestCondition,
                                                         uint32_t guestAttributes,
                                                         int32_t& result) {
    result = EINVAL;
    auto status = validateWritable(memory_, guestCondition, "pthread_cond_init");
    if (!status) return status;
    if (guestAttributes != 0U) {
        status = validateWritable(memory_, guestAttributes, "pthread_cond_init attributes");
        if (!status) return status;
    }
    observedConditions_.insert(guestCondition);
    result = 0;
    return core::Status::ok();
}

core::Status Legacy32PthreadRuntime::destroyCondition(uint32_t guestCondition,
                                                      int32_t& result) {
    result = EINVAL;
    auto status = validateWritable(memory_, guestCondition, "pthread_cond_destroy");
    if (!status) return status;
    observedConditions_.erase(guestCondition);
    result = 0;
    return core::Status::ok();
}

core::Status Legacy32PthreadRuntime::signalCondition(uint32_t guestCondition, int32_t& result) {
    result = EINVAL;
    auto status = validateWritable(memory_, guestCondition, "pthread_cond_signal");
    if (!status) return status;
    observedConditions_.insert(guestCondition);
    // With no suspended guest thread a POSIX signal has no persistent state;
    // successfully dropping it is therefore the exact no-waiter behavior.
    result = 0;
    return core::Status::ok();
}

core::Status Legacy32PthreadRuntime::broadcastCondition(uint32_t guestCondition,
                                                        int32_t& result) {
    result = EINVAL;
    auto status = validateWritable(memory_, guestCondition, "pthread_cond_broadcast");
    if (!status) return status;
    observedConditions_.insert(guestCondition);
    result = 0;
    return core::Status::ok();
}

core::Status Legacy32PthreadRuntime::beginConditionWait(uint32_t guestCondition,
                                                        uint32_t guestMutex,
                                                        int32_t& result,
                                                        uint32_t owner) {
    result = EINVAL;
    auto status = validateWritable(memory_, guestCondition, "pthread_cond_wait");
    if (!status) return status;
    status = validateWritable(memory_, guestMutex, "pthread_cond_wait mutex");
    if (!status) return status;
    observedConditions_.insert(guestCondition);
    if (!lockedMutexes_.contains(guestMutex)) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "pthread_cond_wait requires the guest mutex to be locked");
    }
    if (owner == 0U) owner = 1U;
    if (mutexOwners_.contains(guestMutex) && mutexOwners_.at(guestMutex) != owner) {
        result = EPERM;
        return core::Status::ok();
    }
    lockedMutexes_.erase(guestMutex);
    mutexOwners_.erase(guestMutex);
    mutexDepths_.erase(guestMutex);
    result = 0;
    return core::Status::ok();
}

core::Status Legacy32PthreadRuntime::waitCondition(uint32_t guestCondition,
                                                   uint32_t guestMutex,
                                                   int32_t& result,
                                                   uint32_t owner) {
    auto status = beginConditionWait(guestCondition, guestMutex, result, owner);
    if (!status) return status;
    // Standalone C-ABI execution has no scheduler to suspend this context.
    // Put the mutex back before failing closed so caller-visible state stays sane.
    int32_t lockResult = 0;
    auto relockStatus = lockMutex(guestMutex, lockResult, owner);
    if (!relockStatus) return relockStatus;
    return core::Status::error(core::StatusCode::Unsupported,
                               "pthread_cond_wait requires Legacy32 guest thread scheduling");
}

} // namespace mosaic::legacy32
