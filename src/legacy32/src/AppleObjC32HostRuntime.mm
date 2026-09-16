#include <AppleObjC32HostRuntime.h>

#if defined(__APPLE__)

#import <Foundation/Foundation.h>
#import <objc/runtime.h>

#include "AppleUIKit32Compat.h"
#include "AppleUIKit32StructuralCompat.h"

#include <cstring>
#include <string>

@interface MosaicLegacy32AutoreleasePool : NSObject
- (void)drain;
@end

@implementation MosaicLegacy32AutoreleasePool
- (void)drain {
    // The guest pool lifetime belongs to the isolated Legacy32 generation.
    // Modern Foundation intentionally rejects retaining NSAutoreleasePool,
    // while historical MRC binaries legitimately allocate and drain one.
}
@end

namespace mosaic::legacy32 {
namespace {

const char* skipQualifiers(const char* type) {
    if (type == nullptr) return nullptr;
    while (*type != '\0') {
        switch (*type) {
            case 'r': case 'n': case 'N': case 'o': case 'O': case 'R': case 'V':
                ++type;
                continue;
            default:
                return type;
        }
    }
    return type;
}

BridgeValueKind classifyHostType(const char* rawType) {
    const char* type = skipQualifiers(rawType);
    if (type == nullptr || *type == '\0') return BridgeValueKind::Unknown;
    switch (*type) {
        case 'v': return BridgeValueKind::Void;
        case 'c': case 's': case 'i': case 'l': case 'q': return BridgeValueKind::SignedInteger;
        case 'C': case 'S': case 'I': case 'L': case 'Q': return BridgeValueKind::UnsignedInteger;
        case 'f': return BridgeValueKind::Float;
        case 'd': case 'D': return BridgeValueKind::Double;
        case 'B': return BridgeValueKind::Bool;
        case '@': return BridgeValueKind::Object;
        case '#': return BridgeValueKind::Class;
        case ':': return BridgeValueKind::Selector;
        case '*': return BridgeValueKind::CString;
        case '^': return BridgeValueKind::Pointer;
        case '{': case '[': case '(': case 'b': return BridgeValueKind::Aggregate;
        default: return BridgeValueKind::Unknown;
    }
}

core::Status describeType(const char* type, ObjC32HostType& out) {
    out = {};
    if (type == nullptr || *type == '\0') {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "host Objective-C type encoding is empty");
    }
    out.kind = classifyHostType(type);
    out.encoding = type;
    if (out.kind == BridgeValueKind::Unknown) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "host Objective-C type encoding is unsupported");
    }
    if (out.kind == BridgeValueKind::Void) return core::Status::ok();

    NSUInteger size = 0;
    NSUInteger alignment = 0;
    if (NSGetSizeAndAlignment(type, &size, &alignment) == nullptr || alignment == 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "unable to determine host Objective-C ABI layout");
    }
    out.size = static_cast<size_t>(size);
    out.alignment = static_cast<size_t>(alignment);
    return core::Status::ok();
}

class AppleObjC32HostRuntime final : public ObjC32HostRuntime {
public:
    uintptr_t resolveClass(std::string_view className) override {
        if (className == "NSAutoreleasePool")
            return reinterpret_cast<uintptr_t>([MosaicLegacy32AutoreleasePool class]);
        return reinterpret_cast<uintptr_t>(detail::resolveAppleUIKit32CompatClass(className));
    }

    uintptr_t resolveMetaClass(std::string_view className) override {
        if (className == "NSAutoreleasePool")
            return reinterpret_cast<uintptr_t>(object_getClass([MosaicLegacy32AutoreleasePool class]));
        return reinterpret_cast<uintptr_t>(detail::resolveAppleUIKit32CompatMetaClass(className));
    }

    uintptr_t resolveSelector(std::string_view selectorName) override {
        const std::string name(selectorName);
        return reinterpret_cast<uintptr_t>(sel_registerName(name.c_str()));
    }

    core::Status selectorName(uintptr_t selector, std::string& out) override {
        out.clear();
        if (selector == 0) {
            return core::Status::error(core::StatusCode::InvalidArgument,
                                       "Objective-C selector is null");
        }
        const char* name = sel_getName(reinterpret_cast<SEL>(selector));
        if (name == nullptr || name[0] == '\0') {
            return core::Status::error(core::StatusCode::NotFound,
                                       "unable to resolve Objective-C selector name");
        }
        out = name;
        return core::Status::ok();
    }

    core::Status createString(std::string_view value, uintptr_t& object) override {
        object = 0;
        NSString* string = [[NSString alloc]
            initWithBytes:value.data() length:value.size() encoding:NSUTF8StringEncoding];
        if (string == nil) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "unable to create host NSString from UTF-8");
        }
        object = reinterpret_cast<uintptr_t>((__bridge void*)string);
        return core::Status::ok();
    }

    core::Status stringValue(uintptr_t object, std::string& value) override {
        value.clear();
        if (object == 0) {
            return core::Status::error(core::StatusCode::InvalidArgument,
                                       "host NSString object is null");
        }
        id candidate = (__bridge id)reinterpret_cast<void*>(object);
        if (![candidate isKindOfClass:[NSString class]]) {
            return core::Status::error(core::StatusCode::InvalidArgument,
                                       "host Objective-C object is not an NSString");
        }
        const char* utf8 = [(NSString*)candidate UTF8String];
        if (utf8 == nullptr) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "host NSString cannot be represented as UTF-8");
        }
        value = utf8;
        return core::Status::ok();
    }

    core::Status cstringValue(uintptr_t pointer, size_t maximumBytes,
                              std::string& value) override {
        value.clear();
        if (pointer == 0) return core::Status::ok();
        if (maximumBytes == 0) {
            return core::Status::error(core::StatusCode::InvalidArgument,
                                       "host C-string copy has a zero safety limit");
        }
        const char* bytes = reinterpret_cast<const char*>(pointer);
        const size_t length = ::strnlen(bytes, maximumBytes);
        if (length == maximumBytes) {
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "host C string exceeds the guest bridge safety limit");
        }
        value.assign(bytes, length);
        return core::Status::ok();
    }

    core::Status className(uintptr_t receiver, bool classObject,
                           std::string& out) override {
        out.clear();
        if (receiver == 0) {
            return core::Status::error(core::StatusCode::InvalidArgument,
                                       "Objective-C receiver is null");
        }
        Class cls = classObject
            ? (__bridge Class)reinterpret_cast<void*>(receiver)
            : object_getClass((__bridge id)reinterpret_cast<void*>(receiver));
        const char* name = cls == Nil ? nullptr : class_getName(cls);
        if (name != nullptr && std::strcmp(name, "MosaicLegacy32UIFont") == 0) {
            out = "UIFont";
            return core::Status::ok();
        }
        if (name != nullptr && std::strcmp(name, "MosaicLegacy32AutoreleasePool") == 0) {
            out = "NSAutoreleasePool";
            return core::Status::ok();
        }
        if (name == nullptr || name[0] == '\0') {
            return core::Status::error(core::StatusCode::NotFound,
                                       "unable to resolve Objective-C receiver class name");
        }
        out = name;
        return core::Status::ok();
    }

    core::Status describeMethod(uintptr_t receiver, std::string_view selectorName,
                                bool classMethod, ObjC32HostMethod& out) override {
        out = {};
        if (receiver == 0 || selectorName.empty()) {
            return core::Status::error(core::StatusCode::InvalidArgument,
                                       "host Objective-C method lookup has null receiver/selector");
        }
        const std::string selectorStorage(selectorName);
        SEL selector = sel_registerName(selectorStorage.c_str());
        id target = (__bridge id)reinterpret_cast<void*>(receiver);
        NSMethodSignature* signature = [target methodSignatureForSelector:selector];
        if (signature == nil) {
            return core::Status::error(core::StatusCode::NotFound,
                                       "host Objective-C method is unavailable");
        }

        out.selector = reinterpret_cast<uintptr_t>(selector);
        out.selectorName = selectorStorage;
        out.classMethod = classMethod;
        auto status = describeType(signature.methodReturnType, out.returnType);
        if (!status) return status;
        const NSUInteger count = signature.numberOfArguments;
        if (count < 2) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "host Objective-C signature is missing self/_cmd");
        }
        out.arguments.reserve(static_cast<size_t>(count));
        for (NSUInteger index = 0; index < count; ++index) {
            ObjC32HostType type;
            status = describeType([signature getArgumentTypeAtIndex:index], type);
            if (!status) return status;
            out.arguments.push_back(std::move(type));
        }
        return core::Status::ok();
    }

    void bindGuestObject(uintptr_t hostObject, uint32_t guestObject) override {
        detail::bindAppleUIKit32CompatGuestObject(hostObject, guestObject);
    }

    bool consumeLifecycleRequest(ObjC32HostLifecycleRequest& request) override {
        detail::AppleUIKit32LifecycleRequest appleRequest;
        if (!detail::consumeAppleUIKit32CompatLifecycleRequest(appleRequest)) {
            request = {};
            return false;
        }
        request.guestObject = appleRequest.guestObject;
        request.selector = std::move(appleRequest.selector);
        request.hostArgument = appleRequest.hostArgument;
        request.hostArgument2 = appleRequest.hostArgument2;
        return true;
    }

    void releaseLifecycleArgument(uintptr_t hostArgument) override {
        detail::releaseAppleUIKit32CompatLifecycleArgument(hostArgument);
    }

    bool consumeBlockRequest(ObjC32HostBlockRequest& request) override {
        detail::AppleUIKit32BlockRequest appleRequest;
        if (!detail::consumeAppleUIKit32CompatBlockRequest(appleRequest)) {
            request = {};
            return false;
        }
        request.guestBlock = appleRequest.guestBlock;
        request.guestArgument = appleRequest.guestArgument;
        return true;
    }

    core::Status installGuestCallback(uintptr_t hostObject, std::string_view selector,
                                      size_t objectArgumentCount) override {
        if (!detail::installAppleUIKit32CompatGuestCallback(hostObject, selector,
                                                             objectArgumentCount)) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "unable to install host-to-guest Objective-C callback");
        }
        return core::Status::ok();
    }

    bool consumeTableReloadRequest(ObjC32HostTableReloadRequest& request) override {
        detail::AppleUIKit32TableReloadRequest appleRequest;
        if (!detail::consumeAppleUIKit32CompatTableReloadRequest(appleRequest)) {
            request = {};
            return false;
        }
        request.tableGuestObject = appleRequest.tableGuestObject;
        request.dataSourceGuestObject = appleRequest.dataSourceGuestObject;
        return true;
    }

    core::Status createTableIndexPath(uint32_t row, uint32_t section,
                                      uintptr_t& object) override {
        object = detail::createAppleUIKit32TableIndexPath(row, section);
        if (object == 0) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "unable to create UIKit table index path");
        }
        return core::Status::ok();
    }

    core::Status attachTableCell(uintptr_t table, uintptr_t cell,
                                 uint32_t row, uint32_t section) override {
        if (!detail::attachAppleUIKit32TableCell(table, cell, row, section)) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "unable to attach UIKit table cell");
        }
        return core::Status::ok();
    }

    core::Status presentBitmap(uintptr_t hostView, std::span<const uint8_t> bytes, uint32_t width,
                               uint32_t height, uint32_t bytesPerRow,
                               ObjC32HostPixelFormat format) override {
        if (!detail::presentAppleUIKit32CompatBitmap(hostView, bytes, width, height, bytesPerRow,
                                                      static_cast<uint32_t>(format))) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "unable to present UIKit bitmap");
        }
        return core::Status::ok();
    }

    core::Status invoke(uintptr_t receiver, const ObjC32HostMethod& method,
                        std::span<const ObjC32HostArgument> arguments,
                        ObjC32HostResult& result) override {
        result = {};
        if (receiver == 0 || method.selector == 0) {
            return core::Status::error(core::StatusCode::InvalidArgument,
                                       "host Objective-C invocation has null receiver/selector");
        }
        if (method.arguments.size() < 2 || arguments.size() != method.arguments.size() - 2) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "host Objective-C invocation argument count mismatch");
        }

        id target = (__bridge id)reinterpret_cast<void*>(receiver);
        SEL selector = reinterpret_cast<SEL>(method.selector);
        NSMethodSignature* signature = [target methodSignatureForSelector:selector];
        if (signature == nil || signature.numberOfArguments != method.arguments.size()) {
            return core::Status::error(core::StatusCode::NotFound,
                                       "host Objective-C method changed after description");
        }
        NSInvocation* invocation = [NSInvocation invocationWithMethodSignature:signature];
        invocation.target = target;
        invocation.selector = selector;
        for (size_t index = 0; index < arguments.size(); ++index) {
            const auto& argument = arguments[index];
            const auto& expected = method.arguments[index + 2];
            if (argument.bytes.size() != expected.size) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "host Objective-C argument size mismatch");
            }
            if (!argument.bytes.empty()) {
                [invocation setArgument:const_cast<uint8_t*>(argument.bytes.data())
                                atIndex:static_cast<NSInteger>(index + 2)];
            }
        }
        [invocation retainArguments];
        [invocation invoke];

        result.type = method.returnType;
        const NSUInteger returnLength = signature.methodReturnLength;
        if (method.returnType.kind == BridgeValueKind::Void) return core::Status::ok();
        if (returnLength != method.returnType.size) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "host Objective-C return ABI changed after description");
        }
        result.bytes.resize(static_cast<size_t>(returnLength));
        if (returnLength != 0) [invocation getReturnValue:result.bytes.data()];
        return core::Status::ok();
    }
};

}  // namespace

std::unique_ptr<ObjC32HostRuntime> makeAppleObjC32HostRuntime() {
    return std::make_unique<AppleObjC32HostRuntime>();
}

}  // namespace mosaic::legacy32

#endif
