#pragma once

#include <cstdint>

#include <mosaic/core/Status.h>

namespace mosaic::legacy32 {

class ObjC32HostRuntime;

// Implements CoreFoundation object families through stable Foundation peers
// where Apple documents toll-free/semantic interoperability. Host pointers
// never cross into ARM32; the caller still owns guest proxy creation.
class Legacy32CoreFoundationRuntime final {
  public:
    explicit Legacy32CoreFoundationRuntime(ObjC32HostRuntime& objcRuntime)
        : objcRuntime_(objcRuntime) {}

    core::Status createUUID(uintptr_t& object) const;
    core::Status createUUIDString(uintptr_t uuidObject, uintptr_t& stringObject) const;

  private:
    ObjC32HostRuntime& objcRuntime_;
};

} // namespace mosaic::legacy32
