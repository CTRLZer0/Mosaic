/*
 * Mosaic — legacy iOS ARM32 runtime.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: architecture-neutral boundary to the host Objective-C runtime.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/core/Status.h>
#include <ObjCTypeEncoding.h>

namespace mosaic::legacy32 {

struct ObjC32HostType {
    BridgeValueKind kind = BridgeValueKind::Unknown;
    size_t size = 0;
    size_t alignment = 1;
    std::string encoding;
};

struct ObjC32HostMethod {
    uintptr_t selector = 0;
    std::string selectorName;
    ObjC32HostType returnType;
    std::vector<ObjC32HostType> arguments;
    bool classMethod = false;
};

struct ObjC32HostArgument {
    ObjC32HostType type;
    std::vector<uint8_t> bytes;
};

struct ObjC32HostResult {
    ObjC32HostType type;
    std::vector<uint8_t> bytes;
};

struct ObjC32HostLifecycleRequest {
    uint32_t guestObject = 0;
    std::string selector;
    uintptr_t hostArgument = 0;
    uintptr_t hostArgument2 = 0;
};

struct ObjC32HostTableReloadRequest {
    uint32_t tableGuestObject = 0;
    uint32_t dataSourceGuestObject = 0;
};

struct ObjC32HostBlockRequest {
    uint32_t guestBlock = 0;
    uint32_t guestArgument = 0;
};

enum class ObjC32HostPixelFormat : uint32_t {
    XRGB1555LE = 1,
    RGBA8888 = 2,
};

class ObjC32HostRuntime {
public:
    virtual ~ObjC32HostRuntime() = default;

    virtual uintptr_t resolveClass(std::string_view className) = 0;
    virtual uintptr_t resolveMetaClass(std::string_view className) = 0;
    virtual uintptr_t resolveSelector(std::string_view selectorName) = 0;
    virtual core::Status selectorName(uintptr_t selector, std::string& out) = 0;

    // Foundation-neutral string bridge used by legacy C helpers such as
    // NSStringFromClass/NSClassFromString. Implementations return opaque host
    // Objective-C objects; guest exposure still goes through ObjC32ProxyRegistry.
    virtual core::Status createString(std::string_view value, uintptr_t& object) = 0;
    virtual core::Status stringValue(uintptr_t object, std::string& value) = 0;

    // Copies a host C string into architecture-neutral storage before it is
    // exposed to a 32-bit guest. This keeps host pointers out of guest state.
    virtual core::Status cstringValue(uintptr_t pointer, size_t maximumBytes,
                                      std::string& value) = 0;

    /// Resolves the canonical class name for a host object/class receiver.
    /// `classObject` distinguishes a Class receiver from an instance receiver.
    virtual core::Status className(uintptr_t receiver, bool classObject,
                                   std::string& out) = 0;

    /// Describes the real method installed in the host Objective-C runtime.
    /// `receiver` is either a host object or a host Class according to
    /// `classMethod`. Returned sizes/alignment are host ABI values, never guest
    /// ARM32 values.
    virtual core::Status describeMethod(uintptr_t receiver,
                                        std::string_view selectorName,
                                        bool classMethod,
                                        ObjC32HostMethod& out) = 0;

    /// Invokes an already-described host method. `arguments` excludes implicit
    /// self/_cmd because the host runtime supplies them. Each byte vector must
    /// exactly match the host type size reported by describeMethod().
    virtual core::Status invoke(uintptr_t receiver,
                                const ObjC32HostMethod& method,
                                std::span<const ObjC32HostArgument> arguments,
                                ObjC32HostResult& result) = 0;

    // UIKit compatibility backends may create host shadow objects for a guest
    // Objective-C instance. These hooks let the host report lifecycle work
    // (for example viewDidLoad) without executing guest code from inside the
    // native Objective-C stack. The external runtime performs the re-entry.
    virtual void bindGuestObject(uintptr_t, uint32_t) {}
    virtual bool consumeLifecycleRequest(ObjC32HostLifecycleRequest& request) {
        request = {};
        return false;
    }
    // Lifecycle request object arguments are ownership-transferred by the host
    // queue. The external runtime releases them only after the ARM32 callback
    // has returned, preventing deferred UIKit/Foundation callbacks from exposing
    // stale host objects to the guest.
    virtual void releaseLifecycleArgument(uintptr_t) {}
    virtual bool consumeBlockRequest(ObjC32HostBlockRequest& request) {
        request = {};
        return false;
    }
    virtual core::Status installGuestCallback(uintptr_t, std::string_view, size_t) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "host Objective-C guest callbacks are unavailable");
    }

    // Table data-source callbacks must re-enter the ARM32 guest only after the
    // current native Objective-C invocation has unwound. The Apple UIKit shim
    // queues reload requests here; the external runtime drives the guest
    // numberOfRows/cellForRow state machine and then attaches the returned host
    // shadow cells to the presenter.
    virtual bool consumeTableReloadRequest(ObjC32HostTableReloadRequest& request) {
        request = {};
        return false;
    }
    virtual core::Status createTableIndexPath(uint32_t, uint32_t, uintptr_t& object) {
        object = 0;
        return core::Status::error(core::StatusCode::Unsupported,
                                   "host UIKit table index paths are unavailable");
    }
    virtual core::Status attachTableCell(uintptr_t, uintptr_t, uint32_t, uint32_t) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "host UIKit table cell attachment is unavailable");
    }

    virtual core::Status presentBitmap(uintptr_t, std::span<const uint8_t>, uint32_t, uint32_t,
                                       uint32_t, ObjC32HostPixelFormat) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "host UIKit bitmap presentation is unavailable");
    }
};

}  // namespace mosaic::legacy32
