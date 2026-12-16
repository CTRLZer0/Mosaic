// Mosaic — narrow MSVC-safe ABI surface for CTRLZer0 libobjc2.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>

namespace mosaic::objc::detail::libobjc2 {

struct ObjcClass;
struct ObjcSelector;
struct ObjcMethod;
struct ObjcObject;
struct ObjcProtocol;
struct ObjcIvar;

using Class = ObjcClass*;
using Selector = ObjcSelector*;
using Method = ObjcMethod*;
using Object = ObjcObject*;
using Protocol = ObjcProtocol*;
using Ivar = ObjcIvar*;
using Imp = Object (*)(Object, Selector, ...);

extern "C" {
void mosaic_objc_runtime_initialize(void);
void mosaic_objc_mark_class_permanent_instances(Class cls);
Selector sel_registerName(const char* name);
const char* sel_getName(Selector selector);
Object objc_getClass(const char* name);
Class objc_allocateClassPair(Class superclass, const char* name, size_t extraBytes);
void objc_registerClassPair(Class cls);
void objc_disposeClassPair(Class cls);
Object class_createInstance(Class cls, size_t extraBytes);
Object objc_alloc(Class cls);
Object objc_allocWithZone(Class cls);
Object objc_retainAutoreleaseReturnValue(Object object);
Object objc_storeStrong(Object* location, Object object);
Object objc_storeWeak(Object* location, Object object);
Object objc_loadWeakRetained(Object* location);
void objc_destroyWeak(Object* location);
void objc_setProperty_nonatomic_copy(Object object, Selector selector,
                                     Object value, ptrdiff_t offset);
void* _Block_copy(const void* block);
void _Block_release(const void* block);
void _Block_object_assign(void* destination, const void* object, int flags);
void _Block_object_dispose(const void* object, int flags);
size_t object_getRetainCount_np(Object object);
Object objc_retain(Object object);
void objc_release(Object object);
Object objc_autorelease(Object object);
Object objc_retainAutorelease(Object object);
Object objc_autoreleaseReturnValue(Object object);
Object objc_getProperty(Object object, Selector selector, ptrdiff_t offset, bool atomic);
void objc_setProperty_atomic_copy(Object object, Selector selector,
                                  Object value, ptrdiff_t offset);
void* objc_autoreleasePoolPush(void);
void objc_autoreleasePoolPop(void* pool);
void objc_enumerationMutation(Object object);
void objc_setAssociatedObject(Object object, const void* key, Object value, uintptr_t policy);
int objc_create_block_classes_as_subclasses_of(Class superclass);
Class object_getClass(Object object);
Class class_getSuperclass(Class cls);
Class class_setSuperclass(Class cls, Class superclass);
size_t class_getInstanceSize(Class cls);
const char* class_getName(Class cls);
int class_addMethod(Class cls, Selector name, Imp imp, const char* types);
Imp class_replaceMethod(Class cls, Selector name, Imp imp, const char* types);
Method class_getInstanceMethod(Class cls, Selector selector);
Method class_getClassMethod(Class cls, Selector selector);
Imp method_getImplementation(Method method);
const char* method_getTypeEncoding(Method method);
void method_exchangeImplementations(Method m1, Method m2);

// Direct introspection surface imported by translated Swift/Objective-C
// guests. The declarations mirror libobjc2's C ABI (BOOL is int on Win32).
int class_conformsToProtocol(Class cls, Protocol* protocol);
Ivar* class_copyIvarList(Class cls, unsigned int* outCount);
int class_isMetaClass(Class cls);
int class_respondsToSelector(Class cls, Selector selector);
int class_addProtocol(Class cls, Protocol* protocol);
ptrdiff_t ivar_getOffset(Ivar ivar);
Class objc_lookUpClass(const char* name);
Protocol* objc_getProtocol(const char* name);
Object objc_getAssociatedObject(Object object, const void* key);
void objc_removeAssociatedObjects(Object object);
int objc_delete_weak_refs(Object object);
void call_cxx_destruct(Object object);
void objc_copyWeak(Object* to, Object* from);
Object objc_initWeak(Object* location, Object value);
void objc_moveWeak(Object* to, Object* from);
int objc_sync_enter(Object object);
int objc_sync_exit(Object object);
Object object_dispose(Object object);
Class object_setClass(Object object, Class cls);
int protocol_conformsToProtocol(Protocol* protocol, Protocol* other);
const char* protocol_getName(Protocol* protocol);
int sel_isEqual(Selector lhs, Selector rhs);
Object objc_retainBlock(Object object);
int objc_sync_enter(Object object);
int objc_sync_exit(Object object);

// Extended runtime introspection used by dynamic Xcode frameworks.
Method* class_copyMethodList(Class cls, unsigned int* outCount);
Selector method_getName(Method method);
unsigned int method_getNumberOfArguments(Method method);
char* method_copyArgumentType(Method method, unsigned int index);
Imp method_setImplementation(Method method, Imp imp);
Ivar class_getInstanceVariable(Class cls, const char* name);
const char* ivar_getName(Ivar ivar);
const char* ivar_getTypeEncoding(Ivar ivar);
void* object_getIndexedIvars(Object object);
Object object_getIvar(Object object, Ivar ivar);
void object_setIvar(Object object, Ivar ivar, Object value);
void** class_copyPropertyList(Class cls, unsigned int* outCount);
const char* property_getName(void* property);
char* property_copyAttributeValue(void* property, const char* attributeName);
Protocol** class_copyProtocolList(Class cls, unsigned int* outCount);
Protocol* objc_allocateProtocol(const char* name);
void objc_registerProtocol(Protocol* protocol);
void protocol_addProtocol(Protocol* protocol, Protocol* addition);
void protocol_addMethodDescription(Protocol* protocol, Selector name,
                                   const char* types, int isRequiredMethod,
                                   int isInstanceMethod);
struct ObjcMethodDescription {
    Selector name;
    const char* types;
};
ObjcMethodDescription protocol_getMethodDescription(
    Protocol* protocol, Selector selector, int isRequiredMethod,
    int isInstanceMethod);
ObjcMethodDescription* protocol_copyMethodDescriptionList(
    Protocol* protocol, int isRequiredMethod, int isInstanceMethod,
    unsigned int* outCount);
const char* _protocol_getMethodTypeEncoding(
    Protocol* protocol, Selector selector, int isRequiredMethod,
    int isInstanceMethod);
Class* objc_copyClassList(unsigned int* outCount);
Class objc_getMetaClass(const char* name);
Selector sel_getUid(const char* selectorName);
Imp imp_implementationWithBlock(Object block);
}

inline void ensureRuntimeInitialized() {
    static std::once_flag once;
    std::call_once(once, [] {
        mosaic_objc_runtime_initialize();
    });
}

inline Class classFromObject(Object object) {
    return reinterpret_cast<Class>(object);
}

inline Object objectFromClass(Class cls) {
    return reinterpret_cast<Object>(cls);
}

}  // namespace mosaic::objc::detail::libobjc2
