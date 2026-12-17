// Mosaic — Win32 Foundation provider backed by the shared libobjc2 runtime.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32FoundationProvider.h"
#include "Win32CoreFoundationRuntime.h"
#include "Win32FoundationRuntime.h"

#if defined(_WIN32)

#include <string_view>

#include <mosaic/objc/RuntimeBridge.h>
#include <mosaic/objc/WindowsHostRuntime.h>

namespace mosaic::runtime::detail {
namespace {

std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}

std::string_view foundationSuperclass(std::string_view className) {
    if (className == "NSMutableString") return "NSString";
    if (className == "NSMutableArray") return "NSArray";
    if (className == "NSMutableDictionary") return "NSDictionary";
    if (className == "NSConstantDictionary") return "NSDictionary";
    if (className == "NSMutableData") return "NSData";
    if (className == "NSMutableSet") return "NSSet";
    if (className == "NSMutableOrderedSet") return "NSOrderedSet";
    if (className == "NSOrderedSet") return "NSObject";
    if (className == "NSMutableIndexSet") return "NSIndexSet";
    if (className == "NSConstantArray") return "NSArray";
    if (className == "NSConstantIntegerNumber" ||
        className == "NSConstantDoubleNumber" ||
        className == "NSDecimalNumber") return "NSNumber";
    if (className == "NSMutableCharacterSet") return "NSCharacterSet";
    if (className == "NSMutableAttributedString") return "NSAttributedString";
    if (className == "NSMutableIndexSet") return "NSIndexSet";
    if (className == "NSCountedSet") return "NSMutableSet";
    if (className == "NSBlockOperation" ||
        className == "NSInvocationOperation") return "NSOperation";
    if (className == "NSNumberFormatter" ||
        className == "NSByteCountFormatter" ||
        className == "NSListFormatter" ||
        className == "NSDateFormatter" ||
        className == "NSISO8601DateFormatter") return "NSFormatter";
    if (className == "NSKeyedArchiver" || className == "NSKeyedUnarchiver" ||
        className == "NSArchiver" || className == "NSUnarchiver") return "NSCoder";
    if (className == "NSMutableURLRequest") return "NSURLRequest";
    if (className == "NSMutableURLComponents") return "NSURLComponents";
    if (className == "NSMutableParagraphStyle") return "NSParagraphStyle";
    if (className == "NSInputStream" || className == "NSOutputStream")
        return "NSStream";
    if (className == "NSXMLElement" || className == "NSXMLDocument")
        return "NSXMLNode";
    if (className == "NSURLSessionDataTask" ||
        className == "NSURLSessionDownloadTask" ||
        className == "NSURLSessionUploadTask" ||
        className == "NSURLSessionStreamTask")
        return "NSURLSessionTask";
    if (className == "NSHashTable") return "NSObject";
    return "NSObject";
}
core::Status ensureFoundationClass(std::string_view className, void*& outClass) {
    if (className.empty()) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "Foundation class name is empty");
    }
    if (void* existing = objc::nativeClass(className); existing != nullptr) {
        auto status = win32FoundationPrepareHostClass(className, existing);
        if (!status) return status;
        outClass = existing;
        return core::Status::ok();
    }

    void* objectClass = nullptr;
    auto status = objc::ensureWindowsHostClass("NSObject", {}, objectClass);
    if (!status) return status;
    if (className == "NSObject") {
        outClass = objectClass;
        return core::Status::ok();
    }

    const auto superclassName = foundationSuperclass(className);
    if (superclassName != "NSObject" && objc::nativeClass(superclassName) == nullptr) {
        void* superclass = nullptr;
        status = ensureFoundationClass(superclassName, superclass);
        if (!status) return status;
    }
    status = objc::ensureWindowsHostClass(className, superclassName, outClass);
    if (!status) return status;
    return win32FoundationPrepareHostClass(className, outClass);
}

}  // namespace
bool isWin32FoundationInstallName(std::string_view installName) noexcept {
    const auto slash = installName.find_last_of("/\\");
    const auto base = slash == std::string_view::npos
        ? installName : installName.substr(slash + 1);
    return base == "Foundation" || base == "MY" ||
           base == "CoreFoundation" || base == "MS";
}

core::Status resolveWin32FoundationProviderSymbol(
    std::string_view symbolName,
    uint64_t& guestAddress,
    bool& handled) {
    handled = true;
    const auto symbol = bareSymbol(symbolName);
    constexpr std::string_view kClassPrefix = "OBJC_CLASS_$_";
    constexpr std::string_view kMetaClassPrefix = "OBJC_METACLASS_$_";
    constexpr std::string_view kExceptionTypePrefix = "OBJC_EHTYPE_$_";

    bool metaclass = false;
    std::string_view className;
    if (symbol.starts_with(kClassPrefix)) {
        className = symbol.substr(kClassPrefix.size());
    } else if (symbol.starts_with(kMetaClassPrefix)) {
        className = symbol.substr(kMetaClassPrefix.size());
        metaclass = true;
    } else if (symbol.starts_with(kExceptionTypePrefix)) {
        guestAddress = win32FoundationExceptionTypeSlot(
            symbol.substr(kExceptionTypePrefix.size()));
        return guestAddress != 0
            ? core::Status::ok()
            : core::Status::error(core::StatusCode::InternalError,
                                  "Foundation exception type slot allocation failed");
    } else {
        // NSString constants (NSURL resource keys, locale/calendar keys) and
        // Foundation scalars are Foundation data exports; only unknown symbols
        // fall through to the CoreFoundation data resolver.
        if (win32FoundationDataSymbol(symbolName, guestAddress)) {
            return core::Status::ok();
        }
        return resolveWin32CoreFoundationDataSymbol(
            symbolName, guestAddress, handled);
    }
    void* cls = nullptr;
    auto status = ensureFoundationClass(className, cls);
    if (!status) return status;
    if (cls == nullptr) {
        handled = false;
        return core::Status::ok();
    }

    if (metaclass) {
        cls = objc::nativeMetaClass(className);
        if (cls == nullptr) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "libobjc2 did not expose Foundation metaclass");
        }
    }
    guestAddress = reinterpret_cast<uint64_t>(cls);
    return core::Status::ok();
}

core::Status bindWin32FoundationProviderSymbol(
    std::string_view symbolName, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress, bool& handled) {
    auto status = resolveWin32FoundationProviderSymbol(
        symbolName, guestAddress, handled);
    if (!status || handled) return status;
    status = bindWin32FoundationFunction(
        symbolName, bridge, guestAddress, handled);
    if (!status || handled) return status;
    return bindWin32CoreFoundationSymbol(
        symbolName, bridge, guestAddress, handled);
}

}  // namespace mosaic::runtime::detail

#endif
