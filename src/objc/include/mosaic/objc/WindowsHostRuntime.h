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
// Declares that a host compatibility class conforms to a protocol by name.
// If the protocol is not registered yet, the conformance is applied when the
// protocol is registered from a guest image.
core::Status ensureWindowsHostClassConformsToProtocol(
    void* hostClass, std::string_view protocolName);
void* createWindowsHostObject(void* hostClass, size_t extraBytes = 0);
void* createWindowsGuestObject(uint64_t guestClass);
void* createWindowsGuestObjectWithExtraBytes(uint64_t guestClass,
                                             size_t extraBytes);
using WindowsGuestMemoryAllocator = uint64_t (*)(size_t size,
                                                 size_t alignment);
using WindowsGuestMemoryReleaser = bool (*)(uint64_t address);
void setWindowsGuestObjectMemoryHooks(WindowsGuestMemoryAllocator allocate,
                                      WindowsGuestMemoryReleaser release);
core::Status allocateWindowsHostClass(void* superclass, std::string_view className,
                                      size_t extraBytes, void*& outClass);
void registerWindowsHostClass(void* hostClass);
core::Status addWindowsGuestMethod(void* hostClass, uint64_t selector,
                                   uint64_t guestImplementation,
                                   std::string_view typeEncoding, bool& added);
uint64_t windowsGuestStubCodeAddress();
size_t windowsGuestStubCodeSize();
uint64_t windowsGuestReturnZeroStubAddress();
uint64_t windowsGuestReturnSelfStubAddress();
core::Status addWindowsHostMethodStub(void* hostClass, bool classMethod,
                                      uint64_t selector,
                                      std::string_view typeEncoding,
                                      bool returnSelf);
bool isWindowsHostClass(void* hostClass);
bool isWindowsHostSubclassOf(void* hostClass, void* superclass);
// Marks a host compatibility class from a macOS-only framework as a
// conservative stub: unknown selectors fall back to zero instead of failing.
void markWindowsHostCompatibilityStubClass(void* hostClass);
bool isWindowsHostCompatibilityStubClass(uint64_t classOrObjectToken);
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
uint64_t getWindowsAssociatedObject(uint64_t object, uint64_t key);
void removeWindowsAssociatedObjects(uint64_t object);
bool windowsHostObjectClass(uint64_t object, uint64_t& result);
bool windowsObjectClassToken(uint64_t object, uint64_t& result);
bool windowsObjectOptClassToken(uint64_t object, uint64_t& result);
// Resolves a class object, shadow class pointer, or host object to its guest
// class token and stable runtime identity under one bridge lock, without
// allocating class-name strings. Returns false when the receiver is a plain
// guest object (caller reads its isa and calls again with that class token).
bool windowsResolveRuntimeClassForReceiver(uint64_t receiver,
                                           uint64_t& guestClassToken,
                                           uint64_t& canonicalClass);
bool windowsHostObjectIsKindOfClass(uint64_t object, uint64_t cls);
bool windowsHostClassSuperclass(uint64_t cls, uint64_t& result);
bool windowsRuntimeClassName(uint64_t cls, std::string& result);
// Maps a guest class metadata token to the stable host shadow class pointer
// used as the isa of host-created guest instances; host classes and shadow
// pointers are returned unchanged.
uint64_t windowsRuntimeClassIdentity(uint64_t cls);
bool windowsClassImagePath(uint64_t cls, std::string& result);
// Guest-visible class tokens known to the bridge: host-created classes plus
// guest classes backed by a libobjc2 shadow class.
std::vector<uint64_t> windowsRuntimeClasses();
bool windowsRuntimeClassConformsToProtocol(uint64_t cls, uint64_t protocol);
std::optional<uint64_t> windowsSuperclassToken(uint64_t cls);
bool releaseWindowsHostObject(uint64_t object);
bool handleWindowsEnumerationMutation(uint64_t object);

// objc_addLoadImageFunc callbacks. The runtime must invoke each callback with
// the mach_header of every image that is already loaded and every image loaded
// later, matching dyld/objc4 image-load notification semantics.
void addWindowsLoadImageFunction(uint64_t callback);
std::vector<uint64_t> windowsLoadImageFunctions();

bool windowsObjectRespondsToSelector(uint64_t object, uint64_t selector);
bool windowsClassInstancesRespondToSelector(uint64_t clsToken, uint64_t selector);
uint64_t windowsClassGetInstanceVariable(uint64_t cls, std::string_view name);
bool windowsGuestIvarOffset(uint64_t ivar, uint64_t& offset);
std::vector<uint64_t> windowsClassCopyIvarList(uint64_t cls);
std::string windowsIvarGetName(uint64_t ivar);
std::string windowsIvarGetTypeEncoding(uint64_t ivar);
std::vector<uint64_t> windowsClassCopyMethodList(uint64_t cls);
uint64_t windowsMethodGetName(uint64_t method);
std::string windowsMethodGetTypeEncoding(uint64_t method);
uint32_t windowsMethodGetNumberOfArguments(uint64_t method);
std::string windowsMethodCopyArgumentType(uint64_t method, uint32_t index);
uint64_t windowsMethodSetImplementation(uint64_t method, uint64_t imp);
uint64_t windowsClassReplaceMethod(uint64_t cls, uint64_t selector,
                                   uint64_t imp, std::string_view types);
std::vector<uint64_t> windowsClassCopyPropertyList(uint64_t cls);
std::string windowsPropertyGetName(uint64_t property);
std::string windowsPropertyCopyAttributeValue(uint64_t property,
                                              std::string_view attribute);
std::vector<uint64_t> windowsClassCopyProtocolList(uint64_t cls);
uint64_t windowsObjcAllocateProtocol(std::string_view name);
void windowsObjcRegisterProtocol(uint64_t protocol);
bool windowsProtocolGetMethodDescription(
    uint64_t protocol, uint64_t selector, bool required, bool instance,
    uint64_t& outSelector, std::string& outTypes);
struct WindowsProtocolMethodDescription {
    uint64_t selector = 0;
    std::string types;
};
std::vector<WindowsProtocolMethodDescription>
windowsProtocolCopyMethodDescriptionList(uint64_t protocol, bool required,
                                         bool instance);
std::string windowsProtocolGetMethodTypeEncoding(
    uint64_t protocol, uint64_t selector, bool required, bool instance);
std::vector<uint64_t> windowsObjcCopyClassList();
uint64_t windowsObjcGetMetaClass(std::string_view name);
uint64_t windowsSelGetUid(std::string_view name);
bool windowsObjectIsClass(uint64_t object);
uint64_t windowsObjectGetIndexedIvars(uint64_t object);
uint64_t windowsObjectGetIvar(uint64_t object, uint64_t ivar);
void windowsObjectSetIvar(uint64_t object, uint64_t ivar, uint64_t value);
uint64_t windowsImpImplementationWithBlock(uint64_t block);
uint64_t windowsGuestClassToken(uint64_t clsToken);

}  // namespace mosaic::objc

#endif
