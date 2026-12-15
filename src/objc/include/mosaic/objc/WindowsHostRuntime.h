// Mosaic — Windows-only host Objective-C runtime helpers.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#if defined(_WIN32)

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/objc/RuntimeBridge.h>

namespace mosaic::exec { struct AArch64GuestServiceCallFrame; }

namespace mosaic::objc {

core::Status ensureWindowsHostClass(std::string_view className,
                                    std::string_view superclassName,
                                    void*& outClass);
void* createWindowsHostObject(void* hostClass);
void* createWindowsGuestObject(uint64_t guestClass);
core::Status allocateWindowsHostClass(void* superclass, std::string_view className,
                                      size_t extraBytes, void*& outClass);
void registerWindowsHostClass(void* hostClass);
core::Status addWindowsGuestMethod(void* hostClass, uint64_t selector,
                                   uint64_t guestImplementation,
                                   std::string_view typeEncoding, bool& added);
bool isWindowsHostClass(void* hostClass);
bool isWindowsHostSubclassOf(void* hostClass, void* superclass);
uint64_t retainAutoreleaseReturnWindowsObject(uint64_t object);
bool storeWindowsStrongObject(uint64_t location, uint64_t object);
bool storeWindowsWeakObject(uint64_t location, uint64_t object, uint64_t& result);
bool loadWindowsWeakObject(uint64_t location, uint64_t& result);
bool destroyWindowsWeakObject(uint64_t location);
bool setWindowsHostPropertyNonatomicCopy(uint64_t object, uint64_t selector,
                                         uint64_t value, ptrdiff_t offset);
void* copyWindowsBlock(const void* block);
void releaseWindowsBlock(const void* block);
void assignWindowsBlockObject(void* destination, const void* object, int flags);
void disposeWindowsBlockObject(const void* object, int flags);
core::Status ensureWindowsHostBlockClasses();
std::optional<uint64_t> windowsHostBlockClassStorage(std::string_view symbolName);
std::optional<ObjectiveCMethodResolution> resolveWindowsHostMethod(
    uint64_t receiver, uint64_t selector);
core::Status dispatchWindowsHostRuntimeMessage(
    exec::AArch64GuestServiceCallFrame& frame, bool& handled);
bool isWindowsObjCRuntimeSymbol(std::string_view symbolName);
bool windowsObjCRuntimeSymbolTakesString(std::string_view symbolName);
bool windowsObjCRuntimeSymbolReturnsString(std::string_view symbolName);
// Executes a directly imported libobjc2 entry point. String arguments are
// marshalled by the caller because only the runtime provider owns the guest
// memory map. A non-empty stringResult asks the caller to publish the text
// through its guest-readable arena.
core::Status dispatchWindowsObjCRuntimeSymbol(
    std::string_view symbolName,
    exec::AArch64GuestServiceCallFrame& frame,
    const std::string& stringArgument,
    std::string& stringResult);
bool retainWindowsHostObject(uint64_t object, uint64_t& result);
bool getWindowsHostProperty(uint64_t object, uint64_t selector,
                            ptrdiff_t offset, bool atomic, uint64_t& result);
bool setWindowsHostPropertyAtomicCopy(uint64_t object, uint64_t selector,
                                      uint64_t value, ptrdiff_t offset);
bool autoreleaseWindowsHostObject(uint64_t object, uint64_t& result);
bool retainAutoreleaseWindowsHostObject(uint64_t object, uint64_t& result);
bool autoreleaseReturnWindowsHostObject(uint64_t object, uint64_t& result);
uint64_t pushWindowsAutoreleasePool();
void popWindowsAutoreleasePool(uint64_t pool);
bool setWindowsAssociatedObject(uint64_t object, uint64_t key, uint64_t value, uint64_t policy);
bool windowsHostObjectClass(uint64_t object, uint64_t& result);
bool windowsHostObjectIsKindOfClass(uint64_t object, uint64_t cls);
bool windowsHostClassSuperclass(uint64_t cls, uint64_t& result);
bool windowsRuntimeClassName(uint64_t cls, std::string& result);
// Guest-visible class tokens known to the bridge: host-created classes plus
// guest classes backed by a libobjc2 shadow class.
std::vector<uint64_t> windowsRuntimeClasses();
bool windowsRuntimeClassConformsToProtocol(uint64_t cls, uint64_t protocol);
std::optional<uint64_t> windowsSuperclassToken(uint64_t cls);
bool releaseWindowsHostObject(uint64_t object);
bool handleWindowsEnumerationMutation(uint64_t object);

}  // namespace mosaic::objc

#endif
