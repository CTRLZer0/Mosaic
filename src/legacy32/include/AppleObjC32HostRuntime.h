#pragma once

#include <memory>

#include <ObjC32HostRuntime.h>

namespace mosaic::legacy32 {

/// Creates the Objective-C host adapter backed by Apple's native runtime.
/// Available only when Mosaic is built for an Apple host.
std::unique_ptr<ObjC32HostRuntime> makeAppleObjC32HostRuntime();

}  // namespace mosaic::legacy32
