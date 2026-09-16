#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include <ObjC32HostRuntime.h>
#include <mosaic/core/Status.h>

namespace mosaic::legacy32 {

class Darwin32SyscallDispatcher;

// Provides an NSBundle view rooted at the guest application's mounted bundle.
// Host resource lookup still uses Foundation, while every path crossing back
// into ARM32 is virtualized into the guest namespace.
class Legacy32FoundationBundleBridge final {
  public:
    Legacy32FoundationBundleBridge(Darwin32SyscallDispatcher* files, ObjC32HostRuntime* objcRuntime,
                                   std::string_view guestBundlePath)
        : files_(files), objcRuntime_(objcRuntime), guestBundlePath_(guestBundlePath) {}

    core::Status createMainBundle(uintptr_t bundleClass, uintptr_t& bundleObject) const;
    core::Status rewriteReturnedPath(std::string_view className, std::string_view selectorName,
                                     uintptr_t& object) const;
    core::Status principalClassName(uintptr_t bundleObject, std::string& className) const;

  private:
    Darwin32SyscallDispatcher* files_ = nullptr;
    ObjC32HostRuntime* objcRuntime_ = nullptr;
    std::string guestBundlePath_;
};

} // namespace mosaic::legacy32
