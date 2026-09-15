#pragma once

#include <string_view>
#include <vector>

#include <ObjC32HostRuntime.h>
#include <mosaic/core/Status.h>

namespace mosaic::legacy32 {

class Darwin32SyscallDispatcher;

// Rewrites Foundation filesystem path arguments from the guest namespace into
// the host paths selected by Mosaic's VFS. This keeps NSFileManager coherent
// with libc/open/fopen and prevents guest paths from escaping into the host FS.
class Legacy32FoundationFileBridge final {
  public:
    Legacy32FoundationFileBridge(Darwin32SyscallDispatcher* files, ObjC32HostRuntime* objcRuntime)
        : files_(files), objcRuntime_(objcRuntime) {}

    core::Status rewritePathArguments(std::string_view className, std::string_view selectorName,
                                      std::vector<ObjC32HostArgument>& arguments) const;

  private:
    Darwin32SyscallDispatcher* files_ = nullptr;
    ObjC32HostRuntime* objcRuntime_ = nullptr;
};

} // namespace mosaic::legacy32
