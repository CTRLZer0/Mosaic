#include <Legacy32FoundationBundleBridge.h>

#include <Darwin32Syscall.h>

#include <array>
#include <cstring>

namespace mosaic::legacy32 {
namespace {

bool returnsFilesystemPath(std::string_view selector) {
    return selector == "bundlePath" || selector == "resourcePath" || selector == "executablePath" ||
           selector == "builtInPlugInsPath" || selector == "privateFrameworksPath" ||
           selector == "sharedFrameworksPath" || selector == "sharedSupportPath" ||
           selector == "pathForAuxiliaryExecutable:" || selector == "pathForResource:ofType:" ||
           selector == "pathForResource:ofType:inDirectory:" ||
           selector == "pathForResource:ofType:inDirectory:forLocalization:";
}

ObjC32HostArgument objectArgument(const ObjC32HostType& type, uintptr_t object) {
    ObjC32HostArgument argument;
    argument.type = type;
    argument.bytes.assign(type.size, 0U);
    std::memcpy(argument.bytes.data(), &object, std::min(argument.bytes.size(), sizeof(object)));
    return argument;
}

} // namespace

core::Status Legacy32FoundationBundleBridge::createMainBundle(uintptr_t bundleClass,
                                                              uintptr_t& bundleObject) const {
    bundleObject = 0;
    if (files_ == nullptr || objcRuntime_ == nullptr || guestBundlePath_.empty()) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Legacy32 NSBundle bridge is not configured");
    }
    const auto hostBundlePath = files_->resolveGuestPath(guestBundlePath_);
    if (!hostBundlePath.has_value()) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "Legacy32 guest application bundle is not mounted");
    }

    uintptr_t pathObject = 0;
    auto status = objcRuntime_->createString(*hostBundlePath, pathObject);
    if (!status)
        return status;
    ObjC32HostMethod method;
    status = objcRuntime_->describeMethod(bundleClass, "bundleWithPath:", true, method);
    if (!status)
        return status;
    if (method.arguments.size() != 3U || method.arguments[2].kind != BridgeValueKind::Object ||
        method.returnType.kind != BridgeValueKind::Object) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Legacy32 NSBundle bundleWithPath: signature is unexpected");
    }
    const std::array<ObjC32HostArgument, 1> arguments = {
        objectArgument(method.arguments[2], pathObject)};
    ObjC32HostResult result;
    status = objcRuntime_->invoke(bundleClass, method, arguments, result);
    if (!status)
        return status;
    std::memcpy(&bundleObject, result.bytes.data(),
                std::min(result.bytes.size(), sizeof(bundleObject)));
    if (bundleObject == 0U) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "Legacy32 host could not create the guest NSBundle");
    }
    return core::Status::ok();
}

core::Status Legacy32FoundationBundleBridge::rewriteReturnedPath(std::string_view className,
                                                                 std::string_view selectorName,
                                                                 uintptr_t& object) const {
    if (className != "NSBundle" || object == 0U || !returnsFilesystemPath(selectorName))
        return core::Status::ok();
    if (files_ == nullptr || objcRuntime_ == nullptr) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Legacy32 NSBundle path bridge is not configured");
    }
    std::string hostPath;
    auto status = objcRuntime_->stringValue(object, hostPath);
    if (!status)
        return status;
    const auto guestPath = files_->virtualizeHostPath(hostPath);
    if (!guestPath.has_value()) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "Legacy32 NSBundle returned a path outside the mounted VFS");
    }
    return objcRuntime_->createString(*guestPath, object);
}

core::Status Legacy32FoundationBundleBridge::principalClassName(
    uintptr_t bundleObject, std::string& className) const {
    className.clear();
    if (bundleObject == 0U || objcRuntime_ == nullptr) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "Legacy32 NSBundle principal-class lookup is invalid");
    }

    uintptr_t keyObject = 0U;
    auto status = objcRuntime_->createString("NSPrincipalClass", keyObject);
    if (!status) return status;

    ObjC32HostMethod method;
    status = objcRuntime_->describeMethod(bundleObject, "objectForInfoDictionaryKey:", false, method);
    if (!status) return status;
    if (method.arguments.size() != 3U || method.arguments[2].kind != BridgeValueKind::Object ||
        method.returnType.kind != BridgeValueKind::Object) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Legacy32 NSBundle info-dictionary ABI is unexpected");
    }

    const std::array<ObjC32HostArgument, 1> arguments = {
        objectArgument(method.arguments[2], keyObject)};
    ObjC32HostResult result;
    status = objcRuntime_->invoke(bundleObject, method, arguments, result);
    if (!status) return status;
    uintptr_t value = 0U;
    std::memcpy(&value, result.bytes.data(),
                std::min(result.bytes.size(), sizeof(value)));
    if (value == 0U)
        return core::Status::ok();
    return objcRuntime_->stringValue(value, className);
}

} // namespace mosaic::legacy32
